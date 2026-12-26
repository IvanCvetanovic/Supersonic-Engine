#include "core/PackTool.hpp"

#include <algorithm>
#include <cstdio>
#include <memory>

#include "core/AssetIO.hpp"
#include "core/AtomicFile.hpp"

namespace Supersonic {
namespace {

namespace fs = std::filesystem;

const char* const kUsage =
    "usage: SupersonicPack create <pack> <root> [<subtree>...]   every file under root, or under each subtree of it\n"
    "       SupersonicPack list <pack>                           size, CRC-32 and path of each file\n"
    "       SupersonicPack verify <pack>                         reads every file and checks its CRC-32\n"
    "       SupersonicPack index <root> [<subtree>...]           writes root/supersonic.assetindex for an APK's listing\n";

// The engine's paths are UTF-8 (on Windows a narrow string is the ANSI code page, which is not what the engine names a file by).
std::string utf8(const fs::path& path) {
    const auto text = path.generic_u8string();
    return std::string(reinterpret_cast<const char*>(text.data()), text.size());
}

bool sameFile(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return !b.empty() && fs::equivalent(a, b, ec);
}

// Every regular file under `folder`, named by its path relative to `root`.
bool collect(const fs::path& root, const fs::path& folder, const fs::path& skip, std::vector<PackInput>& out, std::string& error) {
    std::error_code ec;
    fs::recursive_directory_iterator at(folder, ec);
    const fs::recursive_directory_iterator end;
    for (; !ec && at != end; at.increment(ec)) {
        std::error_code entry;
        if (!at->is_regular_file(entry)) continue;
        if (sameFile(at->path(), skip)) continue;
        const std::string name = utf8(at->path().lexically_relative(root));
        if (name == kAssetIndexName) continue;
        std::string logical;
        if (!AssetIO::LogicalPath(name, logical) || logical != name) {
            error = "'" + name + "' is not a name a pack can hold";
            return false;
        }
        out.push_back({name, at->path()});
    }
    if (ec) {
        error = "'" + folder.string() + "' cannot be read: " + ec.message();
        return false;
    }
    return true;
}

int usage(std::ostream& err) {
    err << kUsage;
    return 2;
}

int fail(std::ostream& err, const std::string& why) {
    err << "SupersonicPack: " << why << "\n";
    return 1;
}

} // namespace

bool CollectPackInputs(const fs::path& root, const std::vector<std::string>& subtrees, const fs::path& skip, std::vector<PackInput>& out,
                       std::string& error) {
    out.clear();
    std::error_code ec;
    if (!fs::is_directory(root, ec)) {
        error = "there is no folder '" + root.string() + "'";
        return false;
    }
    if (subtrees.empty()) {
        if (!collect(root, root, skip, out, error)) return false;
    }
    for (const std::string& subtree : subtrees) {
        std::string logical;
        if (!AssetIO::LogicalPath(subtree, logical)) {
            error = "'" + subtree + "' is not a folder inside the root";
            return false;
        }
        const fs::path folder = logical.empty() ? root : root / fs::path(logical);
        if (!fs::is_directory(folder, ec)) {
            error = "there is no folder '" + subtree + "' in '" + root.string() + "'";
            return false;
        }
        if (!collect(root, folder, skip, out, error)) return false;
    }
    std::sort(out.begin(), out.end(), [](const PackInput& a, const PackInput& b) { return a.path < b.path; });
    out.erase(std::unique(out.begin(), out.end(), [](const PackInput& a, const PackInput& b) { return a.path == b.path; }), out.end());
    return true;
}

int RunPackTool(const std::vector<std::string>& args, std::ostream& out, std::ostream& err) {
    if (args.empty()) return usage(err);
    const std::string& command = args.front();
    if (command == "--help" || command == "-h" || command == "help") {
        out << kUsage;
        return 0;
    }

    if (command == "create" || command == "index") {
        const bool create = command == "create";
        const std::size_t rootAt = create ? 2 : 1;
        if (args.size() <= rootAt) return usage(err);
        const fs::path root = args[rootAt];
        const std::vector<std::string> subtrees(args.begin() + static_cast<std::ptrdiff_t>(rootAt) + 1, args.end());
        const fs::path pack = create ? fs::path(args[1]) : fs::path();
        std::vector<PackInput> inputs;
        std::string error;
        if (!CollectPackInputs(root, subtrees, pack, inputs, error)) return fail(err, error);
        if (inputs.empty()) return fail(err, "there is nothing to pack under '" + root.string() + "'");

        if (create) {
            std::uint64_t bytes = 0;
            if (!WritePack(inputs, pack, error, &bytes)) return fail(err, error);
            out << "packed " << inputs.size() << " files, " << bytes << " bytes, into " << pack.string() << "\n";
            return 0;
        }
        AtomicFile file((root / kAssetIndexName).string(), /*binary*/ true);
        if (!file.IsOpen()) return fail(err, "'" + (root / kAssetIndexName).string() + "' cannot be written");
        for (const PackInput& input : inputs) file.Stream() << input.path << '\n';
        if (!file.Stream() || !file.Commit()) return fail(err, "'" + (root / kAssetIndexName).string() + "' could not be written whole");
        out << "indexed " << inputs.size() << " files\n";
        return 0;
    }

    if (command == "list" || command == "verify") {
        if (args.size() != 2) return usage(err);
        std::string error;
        const std::shared_ptr<const PackSource> source = PackSource::OpenFile(args[1], error);
        if (!source) return fail(err, error);
        std::uint64_t bytes = 0;
        for (const PackEntry& entry : source->Entries()) bytes += entry.size;
        if (command == "verify") {
            if (!source->Verify(error)) return fail(err, error);
            out << "verified " << source->Entries().size() << " files, " << bytes << " bytes\n";
            return 0;
        }
        for (const PackEntry& entry : source->Entries()) {
            char crc[16];
            std::snprintf(crc, sizeof(crc), "%08x", static_cast<unsigned>(entry.crc));
            out << entry.size << " " << crc << " " << entry.path << "\n";
        }
        out << source->Entries().size() << " files, " << bytes << " bytes\n";
        return 0;
    }

    return usage(err);
}

} // namespace Supersonic
