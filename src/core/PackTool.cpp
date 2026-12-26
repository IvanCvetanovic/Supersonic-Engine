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
    "usage: SupersonicPack create <pack> <root> [<subtree>...]   every file under root, or under each subtree of it (linked folders followed)\n"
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

// How deep below the root a walk follows. An asset tree is a handful deep; this is what stands between a link into a folder above it and a walk that never ends (which is
// caught by identity first).
constexpr std::size_t kMaxTreeDepth = 32;

// Every file under `folder`, named by its path relative to `root`. Linked files and folders are what they hold, as the packager says (walkTree): `chain` is the folders
// the walk is inside, by identity, so that a link into one of them is refused and not followed for ever.
bool collect(const fs::path& root, const fs::path& folder, const fs::path& skip, std::vector<fs::path>& chain, std::vector<PackInput>& out, std::string& error) {
    std::error_code ec;
    std::vector<fs::path> entries;
    for (fs::directory_iterator at(folder, ec), end; !ec && at != end; at.increment(ec)) entries.push_back(at->path());
    if (ec) {
        error = "'" + utf8(folder) + "' cannot be read: " + ec.message();
        return false;
    }
    std::sort(entries.begin(), entries.end());

    for (const fs::path& entry : entries) {
        const std::string name = utf8(entry.lexically_relative(root));
        std::error_code statError;
        const fs::file_status status = fs::status(entry, statError);
        if (fs::is_directory(status)) {
            if (std::any_of(chain.begin(), chain.end(), [&](const fs::path& above) { return sameFile(entry, above); })) {
                error = "a link loop at '" + name + "'";
                return false;
            }
            if (chain.size() > kMaxTreeDepth) {
                error = "folders nested too deep at '" + name + "'";
                return false;
            }
            chain.push_back(entry);
            if (!collect(root, entry, skip, chain, out, error)) return false;
            chain.pop_back();
            continue;
        }
        if (!fs::is_regular_file(status)) {
            error = "'" + name + "' is not a file or a folder (a link to nothing?)";
            return false;
        }
        if (sameFile(entry, skip) || name == kAssetIndexName) continue;
        std::string logical;
        if (!AssetIO::LogicalPath(name, logical) || logical != name) {
            error = "'" + name + "' is not a name a pack can hold";
            return false;
        }
        out.push_back({name, entry});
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
    std::vector<fs::path> chain{root};
    if (subtrees.empty()) {
        if (!collect(root, root, skip, chain, out, error)) return false;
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
        std::vector<fs::path> inside{root};
        if (!logical.empty()) inside.push_back(folder);
        if (!collect(root, folder, skip, inside, out, error)) return false;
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
