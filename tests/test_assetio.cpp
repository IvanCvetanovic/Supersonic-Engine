// THE ENGINE'S ONE WAY TO READ AN ASSET (HU12, core/AssetIO.hpp): logical paths, a folder as a source, the mounts and their order, listings sorted by bytes, the
// filesystem behind them, and reads from threads while the mounts change. No device, and everything it writes is in a folder of its own under the temp directory.

#include "TestHarness.hpp"

#include "core/AssetIO.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <thread>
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
    scratch.write("mount/list/b.txt", "1");
    scratch.write("mount/list/c.txt", "mount");
    scratch.write("mount/list/B.txt", "1");
    scratch.write("mount/list/_e.txt", "1");
    scratch.write("mount/list/sub/a.txt", "1");
    const InFolder here(scratch.root / "disk");
    const AssetIO::ScopedMount mount(std::make_shared<AssetIO::FolderSource>(scratch.root / "mount"));

    // Byte order: 'B' (0x42) before '_' (0x5F) before 'a' (0x61); a folder's files under "sub/" sort by their whole path.
    const std::vector<std::string> direct = {"list/B.txt", "list/_e.txt", "list/a.txt", "list/b.txt", "list/c.txt"};
    CHECK(AssetIO::ListFiles("list", false) == direct);
    CHECK(AssetIO::ListFiles("./list/", false) == direct);
    const std::vector<std::string> all = {"list/B.txt", "list/_e.txt", "list/a.txt", "list/b.txt", "list/c.txt", "list/sub/a.txt", "list/sub/d.txt"};
    CHECK(AssetIO::ListFiles("list", true) == all);
    CHECK((AssetIO::MountedFiles("list", false) == std::vector<std::string>{"list/B.txt", "list/_e.txt", "list/b.txt", "list/c.txt"}));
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
    const InFolder here(scratch.root / "disk");
    const AssetIO::ScopedMount mount(std::make_shared<AssetIO::FolderSource>(scratch.root / "mount"));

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

void runTests() {
    logicalPaths();
    folderSource();
    nothingMounted();
    overlayOrder();
    listings();
    damagedSource();
    textMode();
    threads();
}

} // namespace

TEST_MAIN("assetio", 90)
