// THE ENGINE'S ONE WAY TO READ AN ASSET (HU12, core/AssetIO.hpp): logical paths, a folder as a source, the mounts and their order, listings sorted by bytes, the
// filesystem behind them, reads from threads while the mounts change, and the pack (core/PackFile.hpp): its round trip, and every way of saying it wrong, and the pack tool (core/PackTool.hpp). No device, and everything it writes is in a folder of its own under the temp directory.

#include "TestHarness.hpp"

#include "core/AssetIO.hpp"
#include "core/PackFile.hpp"
#include "core/AssetIndex.hpp"
#include "core/PackTool.hpp"
#include "core/net/TickCommand.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using namespace Supersonic;
namespace fs = std::filesystem;

// CHECK_EQ prints numbers; a text comparison says both texts.
#define CHECK_TEXT(a, b)                                                                                                    \
    do {                                                                                                                    \
        const std::string _textA = (a);                                                                                     \
        const std::string _textB = (b);                                                                                     \
        CHECK_MSG(_textA == _textB, std::string(#a " == " #b ": got \"") + _textA + "\", expected \"" + _textB + "\"");       \
    } while (false)

namespace {

// A folder of this run's own, removed at the end.
struct Scratch {
    fs::path root;
    Scratch() {
        root = fs::temp_directory_path() / ("supersonic_assetio_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
        fs::create_directories(root);
    }
    ~Scratch() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    fs::path write(const std::string& relative, const std::string& text) const {
        const fs::path path = root / fs::path(std::u8string(relative.begin(), relative.end()));
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << text;
        return path;
    }
};

// Moves the working directory for the life of the object: relative paths in these cases are relative to the case's own folder, as a game's are to its root.
struct InFolder {
    fs::path before{fs::current_path()};
    explicit InFolder(const fs::path& to) { fs::current_path(to); }
    ~InFolder() { fs::current_path(before); }
};

std::string textOf(const std::vector<std::uint8_t>& bytes) { return std::string(bytes.begin(), bytes.end()); }

std::string readText(const std::string& path) {
    std::vector<std::uint8_t> bytes;
    std::string error;
    return AssetIO::Read(path, bytes, error) ? textOf(bytes) : std::string("<no read: " + error + ">");
}

std::string streamText(const std::string& path, std::ios::openmode mode = std::ios::in) {
    const std::unique_ptr<std::istream> file = AssetIO::Open(path, mode);
    if (!file) return "<cannot open>";
    return std::string((std::istreambuf_iterator<char>(*file)), std::istreambuf_iterator<char>());
}

// A source whose file is there and cannot be read, as a damaged pack entry is.
class BrokenSource final : public AssetIO::AssetSource {
public:
    AssetIO::Info Stat(const std::string& logical) const override {
        if (logical == "data/broken.txt") return {AssetIO::Kind::File, 3, 0};
        return {};
    }
    bool Read(const std::string&, std::vector<std::uint8_t>& out, std::string& error) const override {
        out.clear();
        error = "the entry is damaged";
        return false;
    }
    void ListFiles(const std::string&, bool, std::vector<std::string>&) const override {}
    std::string Describe() const override { return "broken"; }
};

void logicalPaths() {
    const struct {
        const char* in;
        bool ok;
        const char* out;
    } rows[] = {
        {"assets/a.png", true, "assets/a.png"},
        {"./assets/a.png", true, "assets/a.png"},
        {"assets\\textures\\a.png", true, "assets/textures/a.png"},
        {"assets//textures/./a.png", true, "assets/textures/a.png"},
        {"assets/scenes/../textures/a.png", true, "assets/textures/a.png"},
        {"assets/", true, "assets"},
        {"", true, ""},
        {".", true, ""},
        {"/etc/passwd", false, ""},
        {"\\\\server\\share", false, ""},
        {"C:/assets/a.png", false, ""},
        {"c:a.png", false, ""},
        {"../a.png", false, ""},
        {"assets/../../a.png", false, ""},
    };
    for (const auto& row : rows) {
        std::string out = "unchanged";
        const bool ok = AssetIO::LogicalPath(row.in, out);
        CHECK_MSG(ok == row.ok && out == row.out, std::string("LogicalPath(\"") + row.in + "\") gave " + (ok ? "true" : "false") + " \"" + out + "\"");
    }
}

void folderSource() {
    const Scratch scratch;
    scratch.write("b.txt", "bee");
    scratch.write("a/z.txt", "zed");
    scratch.write("a/deep/y.txt", "why");

    const AssetIO::FolderSource source(scratch.root);
    CHECK(source.Stat("b.txt").kind == AssetIO::Kind::File);
    CHECK_EQ(source.Stat("b.txt").size, 3u);
    CHECK(source.Stat("a").kind == AssetIO::Kind::Folder);
    CHECK(source.Stat("").kind == AssetIO::Kind::Folder);
    CHECK(source.Stat("missing.txt").kind == AssetIO::Kind::Missing);

    std::vector<std::uint8_t> bytes;
    std::string error;
    CHECK(source.Read("a/z.txt", bytes, error));
    CHECK_TEXT(textOf(bytes), std::string("zed"));
    CHECK(!source.Read("missing.txt", bytes, error));
    CHECK(bytes.empty());
    CHECK(!error.empty());
    CHECK(!source.Read("a", bytes, error));   // a folder is not a file

    std::vector<std::string> direct;
    source.ListFiles("a", false, direct);
    CHECK(direct == std::vector<std::string>{"a/z.txt"});
    std::vector<std::string> all;
    source.ListFiles("", true, all);
    std::sort(all.begin(), all.end());
    CHECK((all == std::vector<std::string>{"a/deep/y.txt", "a/z.txt", "b.txt"}));
    CHECK(source.Describe().find(scratch.root.filename().string()) != std::string::npos);
}

// A folder named by a relative path is that folder, wherever the process stands later: a game that mounts its own assets before the app is made has its working directory
// moved by the app (AnchorAssetRoot), as a pack's file is held by its absolute path.
void folderSourceRelativeRoot() {
    const Scratch scratch;
    scratch.write("game/mods/a.txt", "alpha");
    fs::create_directories(scratch.root / "elsewhere");
    std::shared_ptr<const AssetIO::FolderSource> source;
    {
        const InFolder in(scratch.root / "game");
        source = std::make_shared<AssetIO::FolderSource>("mods");
    }
    const InFolder in(scratch.root / "elsewhere");
    CHECK(source->Stat("a.txt").kind == AssetIO::Kind::File);
    std::vector<std::uint8_t> bytes;
    std::string error;
    CHECK_MSG(source->Read("a.txt", bytes, error), error);
    CHECK_TEXT(textOf(bytes), std::string("alpha"));
}

// A name, and a mount root, with letters outside ASCII, and one (U+65E5) that no Western code page has. A narrow string on Linux is UTF-8 as the mounts' names are, so only a
// Windows build, where a narrow string is the ANSI code page, can fail here (queue BK.HU12.06): what a folder source lists it must also read and stamp.
void folderSourceNonAscii() {
    const Scratch scratch;
    const std::string rootName = "Bj\xc3\xb6rn\xe6\x97\xa5";           // a mount root such as a user's own folder
    const std::string fileName = "\xc3\xa9t\xc3\xa9\xe6\x97\xa5.txt";   // a file in it
    scratch.write(rootName + "/" + fileName, "summer");

    const auto source = std::make_shared<AssetIO::FolderSource>(scratch.root / fs::path(std::u8string(rootName.begin(), rootName.end())));
    std::vector<std::string> listed;
    source->ListFiles("", true, listed);
    CHECK((listed == std::vector<std::string>{fileName}));
    std::vector<std::uint8_t> bytes;
    std::string error;
    CHECK_MSG(source->Read(fileName, bytes, error), error);
    CHECK_TEXT(textOf(bytes), std::string("summer"));
    AssetStat stamp;
    CHECK(source->Stamp(fileName, stamp));
    CHECK_EQ(stamp.size, 6u);

    const AssetIO::ScopedMount mount(source);
    CHECK_TEXT(readText(fileName), std::string("summer"));
    CHECK_TEXT(streamText(fileName), std::string("summer"));
    CHECK(AssetIO::Stamp(fileName, stamp));
}

// The engine's strings are UTF-8, and a narrow path the C runtime opens is read in the process's ANSI code page on Windows: AssetIO::Open hands one to
// std::ifstream, as stb_image does to fopen. The programs carry a manifest that makes that code page UTF-8 (SUPERSONIC_UTF8_MANIFEST).
void narrowPathsOutsideAscii() {
    const Scratch scratch;
    const std::string relative = "assets/\xc3\xa9t\xc3\xa9/\xe6\x97\xa5.txt";
    scratch.write(relative, "summer");
    const InFolder in(scratch.root);
    CHECK_TEXT(readText(relative), std::string("summer"));
    CHECK_TEXT(streamText(relative), std::string("summer"));
    std::ifstream direct(relative, std::ios::binary);
    CHECK_MSG(direct.is_open(), "a narrow UTF-8 path opens the file it names");
}

void nothingMounted() {
    const Scratch scratch;
    scratch.write("data/one.txt", "first line\r\nsecond\n");
    const InFolder here(scratch.root);

    CHECK(!AssetIO::HasMounts());
    CHECK(AssetIO::DescribeMounts().empty());
    // The filesystem, as std::ifstream reads it in the same mode.
    for (const std::ios::openmode mode : {std::ios::in, std::ios::in | std::ios::binary}) {
        std::ifstream file("data/one.txt", mode);
        const std::string expected((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        CHECK_TEXT(streamText("data/one.txt", mode), expected);
    }
    CHECK_TEXT(streamText("data/absent.txt"), std::string("<cannot open>"));
    CHECK_TEXT(streamText("./data/one.txt", std::ios::binary), std::string("first line\r\nsecond\n"));
    const std::unique_ptr<std::istream> atEnd = AssetIO::Open("data/one.txt", std::ios::binary | std::ios::ate);
    CHECK(atEnd != nullptr);
    if (atEnd) CHECK_EQ(static_cast<long long>(atEnd->tellg()), 19ll);

    CHECK(AssetIO::IsFile("data/one.txt"));
    CHECK(!AssetIO::IsFile("data"));
    CHECK(AssetIO::IsFolder("data"));
    CHECK(AssetIO::Exists("data"));
    CHECK(!AssetIO::Exists("data/absent.txt"));
    CHECK_EQ(AssetIO::Stat("data/one.txt").size, 19u);
    std::vector<std::uint8_t> bytes;
    std::string error;
    CHECK(AssetIO::ReadMounted("data/one.txt", bytes, error) == AssetIO::MountedRead::NotMounted);
    CHECK(!AssetIO::Mounted("data/one.txt"));
    CHECK(AssetIO::MountedFiles("data", true).empty());
    CHECK(!AssetIO::MountedFolder("data"));
    CHECK_TEXT(readText("data/one.txt"), std::string("first line\r\nsecond\n"));
    AssetStat disk;
    AssetStat through;
    CHECK(StatAssetFile("data/one.txt", disk));
    CHECK(AssetIO::Stamp("data/one.txt", through));
    CHECK(disk == through);
}

void overlayOrder() {
    const Scratch scratch;
    scratch.write("disk/data/shared.txt", "disk");
    scratch.write("disk/data/only-disk.txt", "only on disk");
    scratch.write("base/data/shared.txt", "base");
    scratch.write("base/data/only-base.txt", "only in base");
    scratch.write("mod/data/shared.txt", "mod");
    const InFolder here(scratch.root / "disk");

    const std::uint64_t before = AssetIO::MountGeneration();
    const auto base = std::make_shared<AssetIO::FolderSource>(scratch.root / "base");
    const auto mod = std::make_shared<AssetIO::FolderSource>(scratch.root / "mod");
    {
        const AssetIO::ScopedMount first(base, 0);
        CHECK(AssetIO::MountGeneration() != before);
        CHECK_TEXT(readText("data/shared.txt"), std::string("base"));          // a mount is before the filesystem
        CHECK_TEXT(readText("data/only-disk.txt"), std::string("only on disk"));   // and the filesystem after every mount
        CHECK_TEXT(readText("data/only-base.txt"), std::string("only in base"));
        CHECK(AssetIO::IsFile("data/only-base.txt"));
        CHECK(AssetIO::Mounted("./data/only-base.txt"));
        CHECK(!AssetIO::Mounted("data/only-disk.txt"));
        {
            const AssetIO::ScopedMount second(mod, 10);
            CHECK_TEXT(readText("data/shared.txt"), std::string("mod"));       // the higher priority first
            CHECK_TEXT(streamText("data/shared.txt"), std::string("mod"));
            const std::vector<std::string> order = AssetIO::DescribeMounts();
            CHECK_EQ(order.size(), size_t{2});
            if (order.size() == 2) {
                CHECK_TEXT(order[0], mod->Describe());
                CHECK_TEXT(order[1], base->Describe());
            }
        }
        CHECK_TEXT(readText("data/shared.txt"), std::string("base"));
        {
            // Equal priorities: the one mounted first is searched first.
            const AssetIO::ScopedMount second(mod, 0);
            CHECK_TEXT(readText("data/shared.txt"), std::string("base"));
        }
        {
            // THE CONTROL: the same two sources with the priorities the other way round give the other bytes, so the order is what decides.
            const AssetIO::ScopedMount second(mod, -1);
            CHECK_TEXT(readText("data/shared.txt"), std::string("base"));
        }
        AssetStat mounted;
        AssetStat onDisk;
        CHECK(AssetIO::Stamp("data/shared.txt", mounted));
        CHECK(StatAssetFile("data/shared.txt", onDisk));
        CHECK(mounted != onDisk);
        const AssetIO::ScopedMount second(mod, -1);
        AssetStat after;
        CHECK(AssetIO::Stamp("data/shared.txt", after));
        CHECK(after != mounted);   // the mount list changed: what a path means may have
    }
    CHECK(!AssetIO::HasMounts());
    CHECK_TEXT(readText("data/shared.txt"), std::string("disk"));
    CHECK_EQ(AssetIO::Mount(nullptr), AssetIO::MountId{0});
    CHECK(!AssetIO::Unmount(0));

    // An absolute path is answered by no mount, even one that names the same file.
    const AssetIO::ScopedMount again(base, 0);
    CHECK_TEXT(readText((scratch.root / "disk/data/shared.txt").string()), std::string("disk"));
}

void listings() {
    const Scratch scratch;
    scratch.write("disk/list/a.txt", "1");
    scratch.write("disk/list/c.txt", "disk");
    scratch.write("disk/list/sub/d.txt", "1");
    // Windows and macOS name "B.txt" and "b.txt" the same file, so there the lower-case one is another name.
#if defined(_WIN32) || defined(__APPLE__)
    const std::string lower = "bb.txt";
#else
    const std::string lower = "b.txt";
#endif
    scratch.write("mount/list/" + lower, "1");
    scratch.write("mount/list/c.txt", "mount");
    scratch.write("mount/list/B.txt", "1");
    scratch.write("mount/list/_e.txt", "1");
    scratch.write("mount/list/sub/a.txt", "1");
    const InFolder here(scratch.root / "disk");
    const AssetIO::ScopedMount mount(std::make_shared<AssetIO::FolderSource>(scratch.root / "mount"));

    // Byte order: 'B' (0x42) before '_' (0x5F) before 'a' (0x61); a folder's files under "sub/" sort by their whole path.
    const std::vector<std::string> direct = {"list/B.txt", "list/_e.txt", "list/a.txt", "list/" + lower, "list/c.txt"};
    CHECK(AssetIO::ListFiles("list", false) == direct);
    CHECK(AssetIO::ListFiles("./list/", false) == direct);
    const std::vector<std::string> all = {"list/B.txt", "list/_e.txt", "list/a.txt", "list/" + lower, "list/c.txt", "list/sub/a.txt", "list/sub/d.txt"};
    CHECK(AssetIO::ListFiles("list", true) == all);
    CHECK((AssetIO::MountedFiles("list", false) == std::vector<std::string>{"list/B.txt", "list/_e.txt", "list/" + lower, "list/c.txt"}));
    CHECK(AssetIO::MountedFolder("list/sub"));
    CHECK(!AssetIO::MountedFolder("list/nothing"));
    CHECK(AssetIO::ListFiles("nothing", true).empty());

    // THE CONTROL: the order an order that ignores case would give is a different one, so the listing above is not that order by chance.
    std::vector<std::string> folded = direct;
    std::sort(folded.begin(), folded.end(), [](const std::string& a, const std::string& b) {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(),
                                            [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) < std::tolower(static_cast<unsigned char>(y)); });
    });
    CHECK(folded != direct);

    // Above 0x7F the bytes are unsigned: a UTF-8 name sorts after every ASCII one.
    scratch.write("mount/utf/\xc3\xa9.txt", "1");
    scratch.write("mount/utf/z.txt", "1");
    CHECK((AssetIO::ListFiles("utf", false) == std::vector<std::string>{"utf/z.txt", "utf/\xc3\xa9.txt"}));
}

void damagedSource() {
    const Scratch scratch;
    scratch.write("data/broken.txt", "disk copy");
    const InFolder here(scratch.root);
    const AssetIO::ScopedMount mount(std::make_shared<BrokenSource>());
    // A mounted file that cannot be read is a failure, never a quiet fall back to whatever the filesystem holds under the name.
    std::vector<std::uint8_t> bytes{1, 2, 3};
    std::string error;
    CHECK(AssetIO::ReadMounted("data/broken.txt", bytes, error) == AssetIO::MountedRead::Failed);
    CHECK(bytes.empty());
    CHECK_TEXT(error, std::string("the entry is damaged"));
    CHECK(!AssetIO::Read("data/broken.txt", bytes, error));
    CHECK_TEXT(streamText("data/broken.txt"), std::string("<cannot open>"));
}

void textMode() {
    CHECK_TEXT(AssetIO::TranslateTextMode("a\r\nb\rc\r\r\n"), std::string("a\nb\rc\r\n"));
    CHECK_TEXT(AssetIO::TranslateTextMode("\r"), std::string("\r"));
    CHECK_TEXT(AssetIO::TranslateTextMode("\r\n\r\n"), std::string("\n\n"));
    CHECK_TEXT(AssetIO::TranslateTextMode(""), std::string());
}

void threads() {
    const Scratch scratch;
    std::map<std::string, std::string> expected;
    for (int i = 0; i < 16; ++i) {
        const std::string name = "data/" + std::to_string(i) + ".bin";
        const std::string text(static_cast<std::size_t>(1000 + i * 137), static_cast<char>('a' + i));
        scratch.write("mount/" + name, text);
        expected[name] = text;
    }
    scratch.write("disk/data/disk.bin", std::string(5000, 'd'));
    scratch.write("other/data/other.bin", "other");
    std::vector<PackInput> packedInputs;
    for (const auto& [name, text] : expected) packedInputs.push_back({"packed/" + name, scratch.root / "mount" / name});
    std::string error;
    CHECK_MSG(WritePack(packedInputs, scratch.root / "threads.sspk", error), error);
    const std::shared_ptr<const PackSource> pack = PackSource::OpenFile(scratch.root / "threads.sspk", error);
    CHECK_MSG(pack != nullptr, error);
    const InFolder here(scratch.root / "disk");
    const AssetIO::ScopedMount mount(std::make_shared<AssetIO::FolderSource>(scratch.root / "mount"));
    const AssetIO::ScopedMount packMount(pack);   // one pack, read by every thread at once

    std::atomic<int> wrong{0};
    std::atomic<int> reads{0};
    std::atomic<bool> stop{false};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t) {
        readers.emplace_back([&, t] {
            std::size_t at = static_cast<std::size_t>(t);
            while (!stop.load()) {
                const std::string name = "data/" + std::to_string(at++ % 16) + ".bin";
                if (readText(name) != expected.at(name)) wrong.fetch_add(1);
                if (readText("packed/" + name) != expected.at(name)) wrong.fetch_add(1);
                if (readText("data/disk.bin") != std::string(5000, 'd')) wrong.fetch_add(1);
                reads.fetch_add(2);
                (void)AssetIO::ListFiles("data", false);
            }
        });
    }
    // The mounts change under the readers, and at least 200 times with reads going on.
    const auto other = std::make_shared<AssetIO::FolderSource>(scratch.root / "other");
    int changes = 0;
    while (changes < 200 || reads.load() < 200) {
        const AssetIO::MountId id = AssetIO::Mount(other, changes % 3);
        AssetIO::Unmount(id);
        ++changes;
        if (changes > 1000000) break;
        std::this_thread::yield();
    }
    stop.store(true);
    for (std::thread& reader : readers) reader.join();
    CHECK(reads.load() >= 200);
    CHECK_EQ(wrong.load(), 0);
}

// ---- The pack (core/PackFile.hpp) -----------------------------------------------------------------------------------------------

std::vector<std::uint8_t> bytesOfFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

void crc32() {
    CHECK_EQ(PackCrc32("123456789", 9), 0xCBF43926u);
    CHECK_EQ(PackCrc32("", 0), 0u);
    // The other CRC-32 of the engine is bit by bit and was written apart: the two agree at every length up to a kilobyte.
    std::vector<std::uint8_t> data;
    std::uint32_t x = 12345;
    for (int i = 0; i < 1024; ++i) {
        x = x * 1103515245u + 12345u;
        data.push_back(static_cast<std::uint8_t>(x >> 16));
        CHECK(PackCrc32(data.data(), data.size()) == Net::Crc32(data.data(), data.size()));
    }
    // Summed in two pieces as in one.
    CHECK_EQ(PackCrc32(data.data() + 100, data.size() - 100, PackCrc32(data.data(), 100)), PackCrc32(data.data(), data.size()));
}

// The files of one small pack, and their bytes.
const std::map<std::string, std::string>& packedFiles() {
    static const std::map<std::string, std::string> files = {
        {"assets/a.txt", "alpha"},
        {"assets/scenes/one.scene", "{\"one\": 1}\n"},
        {"assets/textures/b.bin", std::string("\x00\x01\x02\xff", 4)},
        {"assets/textures/empty.bin", ""},
        {"cache/gltf/c.png", std::string(70000, 'c')},   // past one chunk of the writer
        {"assets/scenes.txt", "sorts before the folder's files"},
    };
    return files;
}

std::vector<PackInput> writeInputs(const Scratch& scratch) {
    std::vector<PackInput> inputs;
    int i = 0;
    for (const auto& [name, text] : packedFiles()) {
        const fs::path file = scratch.write("src/" + std::to_string(i++), text);
        inputs.push_back({name, file});
    }
    return inputs;
}

std::shared_ptr<const PackSource> openBytes(std::vector<std::uint8_t> bytes, std::string& error) {
    return PackSource::Open(MakeMemoryPackReader(std::move(bytes)), "bytes", error);
}

void packRoundTrip() {
    const Scratch scratch;
    const std::vector<PackInput> inputs = writeInputs(scratch);
    std::string error;
    std::uint64_t packed = 0;
    CHECK_MSG(WritePack(inputs, scratch.root / "out/game.sspk", error, &packed), error);
    std::uint64_t total = 0;
    for (const auto& [name, text] : packedFiles()) total += text.size();
    CHECK_EQ(packed, total);

    const std::shared_ptr<const PackSource> pack = PackSource::OpenFile(scratch.root / "out/game.sspk", error);
    CHECK_MSG(pack != nullptr, error);
    if (!pack) return;
    CHECK_EQ(pack->Entries().size(), packedFiles().size());
    for (std::size_t i = 1; i < pack->Entries().size(); ++i) CHECK(pack->Entries()[i - 1].path < pack->Entries()[i].path);
    for (const auto& [name, text] : packedFiles()) {
        std::vector<std::uint8_t> bytes;
        CHECK_MSG(pack->Read(name, bytes, error), error);
        CHECK_TEXT(textOf(bytes), text);
        CHECK(pack->Stat(name).kind == AssetIO::Kind::File);
        CHECK_EQ(pack->Stat(name).size, static_cast<std::uint64_t>(text.size()));
        CHECK_EQ(pack->Stat(name).crc, PackCrc32(text.data(), text.size()));
    }
    CHECK(pack->Verify(error));
    CHECK(pack->Stat("assets").kind == AssetIO::Kind::Folder);
    CHECK(pack->Stat("assets/textures").kind == AssetIO::Kind::Folder);
    CHECK(pack->Stat("").kind == AssetIO::Kind::Folder);
    CHECK(pack->Stat("assets/tex").kind == AssetIO::Kind::Missing);
    CHECK(pack->Stat("assets/a.txt/x").kind == AssetIO::Kind::Missing);
    std::vector<std::uint8_t> bytes;
    CHECK(!pack->Read("assets", bytes, error));
    std::vector<std::string> direct;
    pack->ListFiles("assets", false, direct);
    CHECK((direct == std::vector<std::string>{"assets/a.txt", "assets/scenes.txt"}));
    std::vector<std::string> all;
    pack->ListFiles("assets", true, all);
    CHECK((all == std::vector<std::string>{"assets/a.txt", "assets/scenes.txt", "assets/scenes/one.scene", "assets/textures/b.bin", "assets/textures/empty.bin"}));
    CHECK(pack->Describe().find("game.sspk") != std::string::npos);

    // Mounted, its files are read before the disk's.
    scratch.write("disk/assets/a.txt", "on disk");
    scratch.write("disk/assets/only.txt", "only on disk");
    const InFolder here(scratch.root / "disk");
    const AssetIO::ScopedMount mount(pack);
    CHECK_TEXT(readText("assets/a.txt"), std::string("alpha"));
    CHECK_TEXT(readText("assets/only.txt"), std::string("only on disk"));
    CHECK_TEXT(streamText("cache/gltf/c.png", std::ios::binary), packedFiles().at("cache/gltf/c.png"));
    CHECK((AssetIO::ListFiles("assets", false) == std::vector<std::string>{"assets/a.txt", "assets/only.txt", "assets/scenes.txt"}));

    // THE SAME FILES, THE SAME BYTES, whatever order the caller names them in; a different file, different bytes.
    std::vector<PackInput> reversed(inputs.rbegin(), inputs.rend());
    CHECK(WritePack(reversed, scratch.root / "out/again.sspk", error));
    CHECK(bytesOfFile(scratch.root / "out/again.sspk") == bytesOfFile(scratch.root / "out/game.sspk"));
    std::ofstream(inputs[0].file, std::ios::binary) << "Alpha";
    CHECK(WritePack(inputs, scratch.root / "out/other.sspk", error));
    CHECK(bytesOfFile(scratch.root / "out/other.sspk") != bytesOfFile(scratch.root / "out/game.sspk"));

    // What a writer refuses, leaving what was there.
    const std::vector<std::uint8_t> before = bytesOfFile(scratch.root / "out/game.sspk");
    for (const std::string& bad : {std::string("../up"), std::string("/abs"), std::string("a//b"), std::string("./a"), std::string(""), std::string("a\\b")}) {
        CHECK_MSG(!WritePack({{bad, inputs[0].file}}, scratch.root / "out/game.sspk", error), bad);
    }
    CHECK(!WritePack({{"a", inputs[0].file}, {"a", inputs[1].file}}, scratch.root / "out/game.sspk", error));
    CHECK(!WritePack({{"a", inputs[0].file}, {"a/b", inputs[1].file}}, scratch.root / "out/game.sspk", error));
    CHECK(!WritePack({{"a", scratch.root / "absent"}}, scratch.root / "out/game.sspk", error));
    CHECK(bytesOfFile(scratch.root / "out/game.sspk") == before);
}

// A pack written by this file's own encoder, so that each field can be said wrong.
struct PackSpec {
    struct Row {
        Row(std::string p, std::string d) : path(std::move(p)), data(std::move(d)) {}
        std::string path;
        std::string data;
        int method{0};
        std::optional<std::uint64_t> offset;
        std::optional<std::uint64_t> size;
        std::optional<std::uint16_t> length;
    };
    std::vector<Row> rows;
    std::string magic{"SSPK"};
    std::uint32_t version{1};
    std::uint32_t flags{0};
    std::optional<std::uint32_t> count;
    std::optional<std::uint64_t> tableOffset;
    std::optional<std::uint64_t> tableSize;
    std::string trailing;          // bytes after the last entry, inside the table
    bool badTableCrc{false};
    bool badHeaderCrc{false};

    std::vector<std::uint8_t> encode() const {
        const auto put = [](std::vector<std::uint8_t>& out, std::uint64_t value, int bytes) {
            for (int i = 0; i < bytes; ++i) out.push_back(static_cast<std::uint8_t>(value >> (8 * i)));
        };
        std::vector<std::uint8_t> data;
        std::vector<std::uint8_t> table;
        std::uint64_t at = 40;
        for (const Row& row : rows) {
            put(table, row.length ? *row.length : row.path.size(), 2);
            table.insert(table.end(), row.path.begin(), row.path.end());
            table.push_back(static_cast<std::uint8_t>(row.method));
            put(table, row.offset ? *row.offset : at, 8);
            put(table, row.size ? *row.size : row.data.size(), 8);
            put(table, Net::Crc32(reinterpret_cast<const std::uint8_t*>(row.data.data()), row.data.size()), 4);
            data.insert(data.end(), row.data.begin(), row.data.end());
            at += row.data.size();
        }
        table.insert(table.end(), trailing.begin(), trailing.end());
        std::vector<std::uint8_t> header(magic.begin(), magic.end());
        put(header, version, 4);
        put(header, count ? *count : rows.size(), 4);
        put(header, flags, 4);
        put(header, tableOffset ? *tableOffset : at, 8);
        put(header, tableSize ? *tableSize : table.size(), 8);
        put(header, Net::Crc32(table.data(), table.size()) ^ (badTableCrc ? 1u : 0u), 4);
        put(header, Net::Crc32(header.data(), header.size()) ^ (badHeaderCrc ? 1u : 0u), 4);
        std::vector<std::uint8_t> out = header;
        out.insert(out.end(), data.begin(), data.end());
        out.insert(out.end(), table.begin(), table.end());
        return out;
    }
};

PackSpec twoFiles() {
    PackSpec spec;
    spec.rows.push_back({"a/one.txt", "first"});
    spec.rows.push_back({"b.txt", "second file"});
    return spec;
}

void packRefusals() {
    std::string error;
    // THE CONTROL: the encoder's own pack, as the format says, opens and reads.
    const auto good = openBytes(twoFiles().encode(), error);
    CHECK_MSG(good != nullptr, error);
    if (good) {
        std::vector<std::uint8_t> bytes;
        CHECK(good->Read("a/one.txt", bytes, error));
        CHECK_TEXT(textOf(bytes), std::string("first"));
        CHECK(good->Read("b.txt", bytes, error));
        CHECK_TEXT(textOf(bytes), std::string("second file"));
    }

    const auto refused = [&](const PackSpec& spec, const std::string& phrase) {
        std::string why;
        const auto pack = openBytes(spec.encode(), why);
        CHECK_MSG(pack == nullptr && why.find(phrase) != std::string::npos, "expected \"" + phrase + "\", got \"" + why + "\"");
    };
    const auto with = [](auto change) {
        PackSpec spec = twoFiles();
        change(spec);
        return spec;
    };
    refused(with([](PackSpec& s) { s.magic = "SSPL"; }), "SSPK");
    refused(with([](PackSpec& s) { s.version = 2; }), "version 2");
    refused(with([](PackSpec& s) { s.flags = 1; }), "flags");
    refused(with([](PackSpec& s) { s.badHeaderCrc = true; }), "header is damaged");
    refused(with([](PackSpec& s) { s.badTableCrc = true; }), "table is damaged");
    refused(with([](PackSpec& s) { s.tableOffset = 39; s.tableSize = 0; }), "not where it says");
    refused(with([](PackSpec& s) { s.tableOffset = 1u << 20; }), "not where it says");
    refused(with([](PackSpec& s) { s.tableSize = 3; }), "not where it says");
    refused(with([](PackSpec& s) { s.tableSize = ~std::uint64_t{0}; }), "not where it says");
    refused(with([](PackSpec& s) { s.count = 0xFFFFFFFFu; }), "more entries");
    refused(with([](PackSpec& s) { s.count = 1; }), "after its last entry");
    refused(with([](PackSpec& s) { s.count = 3; }), "more entries");
    // Long enough a table that three entries could be in it, so the count passes the cheap bound and the parse finds the table ended.
    refused(with([](PackSpec& s) { s.rows[0].path = "a/a-name-long-enough-that-three-could-fit.txt"; s.count = 3; }), "cut short");
    refused(with([](PackSpec& s) { s.trailing = "x"; }), "after its last entry");
    refused(with([](PackSpec& s) { s.rows[0].length = std::uint16_t{0}; }), "cut short");
    refused(with([](PackSpec& s) { s.rows[1].length = std::uint16_t{4000}; }), "cut short");
    refused(with([](PackSpec& s) { s.rows[0].path = "../escape"; }), "not one inside a game");
    refused(with([](PackSpec& s) { s.rows[0].path = "/etc/passwd"; }), "not one inside a game");
    refused(with([](PackSpec& s) { s.rows[0].path = "a\\one.txt"; }), "not one inside a game");
    refused(with([](PackSpec& s) { s.rows[0].path = "a//one.txt"; }), "not one inside a game");
    refused(with([](PackSpec& s) { s.rows[0].path = "a/./one.txt"; }), "not one inside a game");
    refused(with([](PackSpec& s) { s.rows[0].path = "C:/one.txt"; }), "not one inside a game");
    refused(with([](PackSpec& s) { s.rows[0].path = std::string("a\0b", 3); }), "not one inside a game");
    refused(with([](PackSpec& s) { s.rows[0].method = 1; }), "method");
    refused(with([](PackSpec& s) { s.rows[0].offset = 39; }), "outside the pack's files");
    refused(with([](PackSpec& s) { s.rows[1].size = 12; }), "outside the pack's files");   // one byte into the table
    refused(with([](PackSpec& s) { s.rows[0].offset = ~std::uint64_t{0}; }), "outside the pack's files");
    refused(with([](PackSpec& s) { s.rows[0].size = ~std::uint64_t{0}; }), "outside the pack's files");
    refused(with([](PackSpec& s) { s.rows[0].offset = 45; s.rows[0].size = ~std::uint64_t{0} - 40; }), "outside the pack's files");
    refused(with([](PackSpec& s) { std::swap(s.rows[0], s.rows[1]); }), "order");
    refused(with([](PackSpec& s) { s.rows[1].path = "a/one.txt"; }), "order");
    refused(with([](PackSpec& s) { s.rows[0].path = "b"; s.rows[1].path = "b/c"; }), "as a file and as a folder");
    refused(with([](PackSpec& s) { s.rows.insert(s.rows.begin(), {"a", "x"}); s.rows.insert(s.rows.begin() + 1, {"a.txt", "y"}); }), "as a file and as a folder");

    // Not a pack at all.
    for (const std::vector<std::uint8_t>& junk : {std::vector<std::uint8_t>{}, std::vector<std::uint8_t>(39, 'S'), std::vector<std::uint8_t>(4096, 0)}) {
        std::string why;
        CHECK(openBytes(junk, why) == nullptr);
        CHECK(!why.empty());
    }
    std::string why;
    CHECK(PackSource::OpenFile("no/such/pack.sspk", why) == nullptr);
    CHECK(!why.empty());
}

// Every byte of a written pack flipped, and every length it can be cut to: refused at open or at read, never a quiet wrong byte.
void packDamage() {
    const Scratch scratch;
    scratch.write("src/x", "the first file's bytes");
    scratch.write("src/y", "the second");
    std::string error;
    CHECK(WritePack({{"d/x", scratch.root / "src/x"}, {"y", scratch.root / "src/y"}}, scratch.root / "p.sspk", error));
    const std::vector<std::uint8_t> good = bytesOfFile(scratch.root / "p.sspk");
    CHECK(!good.empty());

    const auto whole = [&](std::vector<std::uint8_t> bytes) {
        std::string why;
        const auto pack = openBytes(std::move(bytes), why);
        if (!pack) return false;
        std::vector<std::uint8_t> x;
        std::vector<std::uint8_t> y;
        return pack->Read("d/x", x, why) && pack->Read("y", y, why) && textOf(x) == "the first file's bytes" && textOf(y) == "the second" && pack->Entries().size() == 2;
    };
    CHECK(whole(good));
    int taken = 0;   // flips after which both files still read
    int quiet = 0;   // reads that said they worked and gave other bytes
    for (std::size_t i = 0; i < good.size(); ++i) {
        std::vector<std::uint8_t> bytes = good;
        bytes[i] ^= 0x5A;
        std::string why;
        const auto pack = openBytes(std::move(bytes), why);
        if (!pack) continue;
        std::vector<std::uint8_t> x;
        std::vector<std::uint8_t> y;
        const bool readX = pack->Read("d/x", x, why);
        const bool readY = pack->Read("y", y, why);
        if (readX && textOf(x) != "the first file's bytes") ++quiet;
        if (readY && textOf(y) != "the second") ++quiet;
        if (readX && readY) ++taken;
    }
    CHECK_EQ(quiet, 0);
    CHECK_EQ(taken, 0);
    // A flip in a file's own bytes opens (the header and the table are whole) and fails at the read, which says why.
    {
        std::vector<std::uint8_t> bytes = good;
        bytes[40] ^= 0x01;
        std::string why;
        const auto pack = openBytes(std::move(bytes), why);
        CHECK_MSG(pack != nullptr, why);
        if (pack) {
            std::vector<std::uint8_t> x{1};
            CHECK(!pack->Read("d/x", x, why));
            CHECK(x.empty());
            CHECK_MSG(why.find("damaged") != std::string::npos, why);
            CHECK(!pack->Verify(why));
            CHECK_MSG(why.find("d/x") != std::string::npos, why);
        }
    }
    for (std::size_t length = 0; length < good.size(); ++length) {
        std::string why;
        CHECK(openBytes(std::vector<std::uint8_t>(good.begin(), good.begin() + static_cast<std::ptrdiff_t>(length)), why) == nullptr);
    }
    std::vector<std::uint8_t> longer = good;
    longer.push_back(0);
    std::string why;
    CHECK(openBytes(longer, why) == nullptr);

    // THE CONTROL: the same flip in a file's byte with that file's CRC and the table's and the header's rewritten to match is taken, so it is the checksum that catches it.
    PackSpec spec;
    spec.rows.push_back({"d/x", "the first file's bytes"});
    spec.rows.push_back({"y", "the second"});
    spec.rows[0].data[0] = 'T';
    const auto reforged = openBytes(spec.encode(), why);
    CHECK_MSG(reforged != nullptr, why);
    if (reforged) {
        std::vector<std::uint8_t> x;
        CHECK(reforged->Read("d/x", x, why));
        CHECK_TEXT(textOf(x), std::string("The first file's bytes"));
    }
}

// ---- The pack tool (core/PackTool.hpp) -------------------------------------------------------------------------------------------

struct ToolRun {
    int status{-1};
    std::string out;
    std::string err;
};

ToolRun tool(const std::vector<std::string>& args) {
    std::ostringstream out;
    std::ostringstream err;
    ToolRun run;
    run.status = RunPackTool(args, out, err);
    run.out = out.str();
    run.err = err.str();
    return run;
}

std::vector<std::string> pathsIn(const fs::path& pack) {
    std::string error;
    const std::shared_ptr<const PackSource> source = PackSource::OpenFile(pack, error);
    std::vector<std::string> paths;
    if (source)
        for (const PackEntry& entry : source->Entries()) paths.push_back(entry.path);
    return paths;
}

void packTool() {
    const Scratch scratch;
    scratch.write("game/assets/a.txt", "alpha");
    scratch.write("game/assets/sub/b.txt", "beta!");
    scratch.write("game/cache/c.bin", "c");
    scratch.write("game/other.txt", "not asked for");
    const std::string root = (scratch.root / "game").string();
    const std::string pack = (scratch.root / "out.sspk").string();

    ToolRun run = tool({"create", pack, root, "assets", "cache"});
    CHECK_MSG(run.status == 0, run.err);
    CHECK_MSG(run.out.find("3 files, 11 bytes") != std::string::npos, run.out);
    CHECK((pathsIn(pack) == std::vector<std::string>{"assets/a.txt", "assets/sub/b.txt", "cache/c.bin"}));

    // THE CONTROL: with no subtree every file is in it, other.txt too.
    const std::string whole = (scratch.root / "whole.sspk").string();
    CHECK_EQ(tool({"create", whole, root}).status, 0);
    CHECK((pathsIn(whole) == std::vector<std::string>{"assets/a.txt", "assets/sub/b.txt", "cache/c.bin", "other.txt"}));
    // A pack written inside the root does not take itself in, and a second time gives the same bytes.
    const std::string inside = (scratch.root / "game/assets/self.sspk").string();
    CHECK_EQ(tool({"create", inside, root, "assets"}).status, 0);
    const std::vector<std::uint8_t> first = bytesOfFile(inside);
    CHECK_EQ(tool({"create", inside, root, "assets"}).status, 0);
    CHECK(bytesOfFile(inside) == first);
    CHECK((pathsIn(inside) == std::vector<std::string>{"assets/a.txt", "assets/sub/b.txt"}));
    fs::remove(inside);

    run = tool({"list", pack});
    CHECK_EQ(run.status, 0);
    const std::size_t a = run.out.find("assets/a.txt");
    const std::size_t b = run.out.find("assets/sub/b.txt");
    CHECK_MSG(a != std::string::npos && b != std::string::npos && a < b, run.out);
    CHECK_MSG(run.out.find("5 ") != std::string::npos && run.out.find("3 files, 11 bytes") != std::string::npos, run.out);

    run = tool({"verify", pack});
    CHECK_MSG(run.status == 0, run.err);
    std::vector<std::uint8_t> bytes = bytesOfFile(pack);
    CHECK(bytes.size() > kPackHeaderBytes);
    if (bytes.size() > kPackHeaderBytes) bytes[kPackHeaderBytes] ^= 0x01;   // the first byte of assets/a.txt
    const std::string damaged = scratch.write("damaged.sspk", std::string(bytes.begin(), bytes.end())).string();
    run = tool({"verify", damaged});
    CHECK_EQ(run.status, 1);
    CHECK_MSG(run.err.find("assets/a.txt") != std::string::npos, run.err);
    CHECK_EQ(tool({"verify", (scratch.root / "absent.sspk").string()}).status, 1);
    CHECK_EQ(tool({"list", (scratch.root / "game/other.txt").string()}).status, 1);

    // What is refused, and how: a usage error is 2, a failure 1, and neither leaves a pack behind.
    for (const std::vector<std::string>& usage : std::vector<std::vector<std::string>>{
             {}, {"frobnicate"}, {"create"}, {"create", pack}, {"list"}, {"verify", pack, "extra"}, {"index"}}) {
        CHECK_EQ(tool(usage).status, 2);
    }
    CHECK_EQ(tool({"--help"}).status, 0);
    const std::string never = (scratch.root / "never.sspk").string();
    CHECK_EQ(tool({"create", never, (scratch.root / "nowhere").string()}).status, 1);
    CHECK_EQ(tool({"create", never, root, "nothing"}).status, 1);
    run = tool({"create", never, root, "../game"});
    CHECK_EQ(run.status, 1);
    CHECK_MSG(run.err.find("../game") != std::string::npos, run.err);
    fs::create_directories(scratch.root / "empty");
    CHECK_EQ(tool({"create", never, (scratch.root / "empty").string()}).status, 1);
    CHECK(!fs::exists(never));

    // The index: the same names, one per line, and not itself the next time.
    run = tool({"index", root, "assets"});
    CHECK_MSG(run.status == 0, run.err);
    const fs::path index = scratch.root / "game" / kAssetIndexName;
    const std::vector<std::uint8_t> written = bytesOfFile(index);
    CHECK_TEXT(textOf(written), std::string("assets/a.txt\nassets/sub/b.txt\n"));
    CHECK_EQ(tool({"index", root}).status, 0);
    const std::vector<std::uint8_t> all = bytesOfFile(index);
    CHECK_TEXT(textOf(all), std::string("assets/a.txt\nassets/sub/b.txt\ncache/c.bin\nother.txt\n"));
    // What the tool wrote is what the Android backend reads back (core/AssetIndex.hpp).
    AssetIndex read;
    std::string why;
    CHECK_MSG(AssetIndex::Parse(textOf(all), read, why), why);
    std::vector<std::string> listed;
    read.ListFiles("", true, listed);
    CHECK_EQ(listed.size(), std::size_t{4});
    CHECK(read.HasFile("assets/sub/b.txt") && read.HasFolder("assets/sub") && !read.HasFile("assets/sub"));
}

// A pack, and an index, in a folder and under a name with letters outside ASCII (queue BK.HU12.06: only Windows, where a narrow string is not UTF-8, can fail here).
void packNonAscii() {
    const Scratch scratch;
    const std::string folder = "Bj\xc3\xb6rn\xe6\x97\xa5";
    const std::string packName = "j\xc3\xa9u\xe6\x97\xa5.sspk";
    scratch.write(folder + "/in/assets/a.txt", "alpha");
    const fs::path base = scratch.root / fs::path(std::u8string(folder.begin(), folder.end()));
    const fs::path pack = base / "out" / fs::path(std::u8string(packName.begin(), packName.end()));
    std::string error;
    CHECK_MSG(WritePack({{"assets/a.txt", base / "in" / "assets" / "a.txt"}}, pack, error), error);
    const std::shared_ptr<const PackSource> source = PackSource::OpenFile(pack, error);
    CHECK_MSG(source != nullptr, error);
    if (!source) return;
    CHECK_TEXT(source->Describe(), "pack " + packName);
    std::vector<std::uint8_t> bytes;
    CHECK_MSG(source->Read("assets/a.txt", bytes, error), error);
    CHECK_TEXT(textOf(bytes), std::string("alpha"));
    CHECK_MSG(!PackSource::OpenFile(base / "absent.sspk", error) && error.find(folder) != std::string::npos, "a sentence, in UTF-8: " + error);
}

// A linked folder is what it holds, as the packager says (walkTree): a pack made by hand, or an APK's index, from a tree with one must not leave it out.
void packToolLinks() {
    const Scratch scratch;
    scratch.write("root/assets/a.txt", "alpha");
    scratch.write("shared/x.txt", "ex");
    scratch.write("shared/deep/y.txt", "why");
    const fs::path root = scratch.root / "root";
    std::error_code folder;
    std::error_code file;
    fs::create_directory_symlink(scratch.root / "shared", root / "assets" / "shared", folder);
    fs::create_symlink(scratch.root / "shared" / "x.txt", root / "assets" / "f.txt", file);
    if (folder || file) {
        ::test::notChecked("a symlink cannot be made here: links inside the tree the pack tool packs");
        return;
    }
    const std::vector<std::string> expected = {"assets/a.txt", "assets/f.txt", "assets/shared/deep/y.txt", "assets/shared/x.txt"};
    const std::string pack = (scratch.root / "out.sspk").string();
    ToolRun run = tool({"create", pack, root.string()});
    CHECK_MSG(run.status == 0, run.err);
    CHECK_MSG(pathsIn(pack) == expected, run.out);
    run = tool({"create", pack, root.string(), "assets"});
    CHECK_MSG(run.status == 0 && pathsIn(pack) == expected, run.err);
    run = tool({"index", root.string()});
    CHECK_MSG(run.status == 0, run.err);
    CHECK_TEXT(textOf(bytesOfFile(root / kAssetIndexName)), std::string("assets/a.txt\nassets/f.txt\nassets/shared/deep/y.txt\nassets/shared/x.txt\n"));
    fs::remove(root / kAssetIndexName);

    // A link into a folder above it is a loop, and a link to nothing is not a file: both are said and nothing is written, not left out or walked for ever.
    const std::string never = (scratch.root / "never.sspk").string();
    std::error_code loop;
    fs::create_directory_symlink(root / "assets", root / "assets" / "back", loop);
    CHECK(!loop);
    run = tool({"create", never, root.string()});
    CHECK_EQ(run.status, 1);
    CHECK_MSG(run.err.find("loop") != std::string::npos && run.err.find("assets/back") != std::string::npos, run.err);
    fs::remove(root / "assets" / "back");

    fs::create_symlink(scratch.root / "nowhere", root / "assets" / "dangling", loop);
    CHECK(!loop);
    run = tool({"create", never, root.string()});
    CHECK_EQ(run.status, 1);
    CHECK_MSG(run.err.find("assets/dangling") != std::string::npos, run.err);
    CHECK(!fs::exists(never));
}

// The file list an APK's assets are listed by (core/AssetIndex.hpp): AAssetDir names no folder, so the index says what there is.
void assetIndex() {
    AssetIndex index;
    std::string error;
    CHECK_MSG(AssetIndex::Parse("b/x\r\nassets/scenes/A.scene\n\nassets/a\nassets/scenes/b/c\nassets/a\n", index, error), error);
    CHECK_EQ(index.size(), std::size_t{4});
    CHECK(index.HasFile("assets/a") && index.HasFile("b/x") && index.HasFile("assets/scenes/b/c"));
    CHECK(!index.HasFile("assets") && !index.HasFile("assets/scenes") && !index.HasFile("") && !index.HasFile("assets/A"));
    CHECK(index.HasFolder("") && index.HasFolder("assets") && index.HasFolder("assets/scenes") && index.HasFolder("assets/scenes/b"));
    CHECK(!index.HasFolder("assets/a") && !index.HasFolder("assets/scene") && !index.HasFolder("asset") && !index.HasFolder("assets/scenes/b/c"));

    const auto listed = [&](const std::string& folder, bool recursive) {
        std::vector<std::string> out;
        index.ListFiles(folder, recursive, out);
        std::string joined;
        for (const std::string& path : out) joined += path + ";";
        return joined;
    };
    CHECK_TEXT(listed("assets", false), std::string("assets/a;"));
    CHECK_TEXT(listed("assets", true), std::string("assets/a;assets/scenes/A.scene;assets/scenes/b/c;"));
    CHECK_TEXT(listed("assets/scenes", false), std::string("assets/scenes/A.scene;"));
    CHECK_TEXT(listed("", false), std::string());
    CHECK_TEXT(listed("", true), std::string("assets/a;assets/scenes/A.scene;assets/scenes/b/c;b/x;"));
    CHECK_TEXT(listed("assets/a", true), std::string());

    for (const char* bad : {"/abs\n", "a/../b\n", "a//b\n", "./a\n", "a\\b\n", "c:/x\n", "a/\n"}) {
        AssetIndex refused;
        std::string why;
        CHECK_MSG(!AssetIndex::Parse(std::string("ok\n") + bad, refused, why), std::string("refused: ") + bad);
        CHECK_MSG(why.find("line 2") != std::string::npos && refused.size() == 0, "naming the line, and keeping nothing: " + why);
    }
    AssetIndex both;
    std::string why;
    CHECK_MSG(!AssetIndex::Parse("a\na/b\n", both, why), "a file that is also a folder");
    CHECK_MSG(AssetIndex::Parse("", both, why) && both.size() == 0 && both.HasFolder(""), why);
}

void runTests() {
    logicalPaths();
    folderSource();
    folderSourceNonAscii();
    folderSourceRelativeRoot();
    narrowPathsOutsideAscii();
    nothingMounted();
    overlayOrder();
    listings();
    damagedSource();
    textMode();
    threads();
    crc32();
    packRoundTrip();
    packRefusals();
    packDamage();
    packTool();
    packNonAscii();
    packToolLinks();
    assetIndex();
}

} // namespace

TEST_MAIN("assetio", 1440)
