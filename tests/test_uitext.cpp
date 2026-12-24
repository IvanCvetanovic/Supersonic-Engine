// Tests for the UI's text (S13): the named faces a label, a button or a field can be drawn in (core/UIFonts.hpp), and what draws and measures with them.
//
// No device and no window: an ImGui context with no backend, declared to be one that makes its own textures, which is all the draw lists need. The fonts are the
// two fixture faces of tests/fixtures/ui/fonts (subsets, with their licences beside them): one holds Latin and Arabic (and the Arabic presentation forms, and
// U+2026), the other Latin and Japanese kana and a few ideographs, so "this face has that script and the other does not" is a fact of the files and not a guess
// about a platform's fonts. WORKING_DIRECTORY is the repository root (tests/CMakeLists.txt), where those files are.

#include "TestHarness.hpp"

#include "core/Components.hpp"
#include "core/EventQueue.hpp"
#include "core/Log.hpp"
#include "core/UICanvas.hpp"
#include "core/UIFonts.hpp"
#include "core/UISystem.hpp"

#include "imgui.h"
#include "imgui_internal.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <cmath>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace Supersonic;

namespace {

const std::string kArabic = "tests/fixtures/ui/fonts/SupersonicFixtureArabic.ttf";
const std::string kJapanese = "tests/fixtures/ui/fonts/SupersonicFixtureJapanese.ttf";
const std::string kTable = "tests/fixtures/ui/fonts.json";
const std::string kOpenType = "tests/fixtures/ui/fonts/SupersonicFixtureOpenType.otf";    // 'OTTO': CFF outlines, the kind Noto's CJK faces ship as
const std::string kCollection = "tests/fixtures/ui/fonts/SupersonicFixtureCollection.ttc";   // 'ttcf': two faces (A and B, C and D); the first is used

// A context with no graphics backend at all (the same one test_uilayer makes): ImGui 1.92 builds glyphs on demand, and declaring RendererHasTextures is the whole of
// what a backend has to provide for the draw data to be produced on the CPU.
struct HeadlessImGui {
    HeadlessImGui() {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(1920.0f, 1080.0f);
        io.DeltaTime = 1.0f / 60.0f;
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.IniFilename = nullptr;
    }
    ~HeadlessImGui() { ImGui::DestroyContext(); }
    HeadlessImGui(const HeadlessImGui&) = delete;
    HeadlessImGui& operator=(const HeadlessImGui&) = delete;
};

fs::path scratch() { return fs::temp_directory_path() / "supersonic_uitext_test"; }

void write(const fs::path& path, const std::string& text) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream(path, std::ios::binary) << text;
}

std::string readAll(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

// How many error lines of UIFonts' name the file, and say `what`.
int errorsAbout(const std::string& file, const std::string& what) {
    int count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level != Log::Level::Error || entry.category != "UIFonts") continue;
        if (entry.message.find(file) != std::string::npos && entry.message.find(what) != std::string::npos) ++count;
    }
    return count;
}

// The box every vertex of one colour lands in: for a run of glyphs, their ink.
struct Extent {
    float minX{1e9f}, minY{1e9f}, maxX{-1e9f}, maxY{-1e9f};
    int vertices{0};
    float width() const { return maxX - minX; }
    float height() const { return maxY - minY; }
};

Extent extentOf(ImU32 colour) {
    Extent out;
    const ImDrawData* data = ImGui::GetDrawData();
    for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
        const ImDrawList* commands = data->CmdLists[list];
        for (const ImDrawVert& vertex : commands->VtxBuffer) {
            if (vertex.col != colour) continue;
            out.minX = std::min(out.minX, vertex.pos.x);
            out.minY = std::min(out.minY, vertex.pos.y);
            out.maxX = std::max(out.maxX, vertex.pos.x);
            out.maxY = std::max(out.maxY, vertex.pos.y);
            ++out.vertices;
        }
    }
    return out;
}

constexpr ImU32 kUi = IM_COL32(11, 222, 33, 255);      // what the system draws in
constexpr ImU32 kProbe = IM_COL32(222, 11, 33, 255);   // what a direct AddText draws in, the same string in the same face

// One frame: the registry's UI drawn by the system, and `probe` (if any) drawn into the same window by hand. The draw data is left for extentOf.
void frame(entt::registry& registry, const std::function<void(ImDrawList*)>& probe = {}) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    if (probe) probe(ImGui::GetWindowDrawList());
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f);
    UISystem::Render(registry, UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    ImGui::End();
    ImGui::Render();
}

glm::vec4 toVec4(ImU32 color) {
    return glm::vec4(static_cast<float>((color >> IM_COL32_R_SHIFT) & 0xFF) / 255.0f, static_cast<float>((color >> IM_COL32_G_SHIFT) & 0xFF) / 255.0f,
                     static_cast<float>((color >> IM_COL32_B_SHIFT) & 0xFF) / 255.0f, static_cast<float>((color >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f);
}

// The three faces of the fixture table, queued, then built into a fresh context.
void defineTheFixtureFaces() {
    UIFonts::Reset();
    const UIFonts::TableResult table = UIFonts::LoadTable(kTable);
    CHECK_MSG(table.ok && table.faces == 3, "the fixture table loads three faces: " + table.message);
}

} // namespace

// --- the table and the queue: no ImGui involved --------------------------------------------------------------------------------------------------------------

static void testDefineRefusesWhatCannotBeAFaceAndRemembersWhatCan() {
    UIFonts::Reset();
    CHECK_MSG(!UIFonts::Define("", {kArabic}), "a face needs a name");
    CHECK_MSG(!UIFonts::Define("x", {}), "and at least one file");
    CHECK_MSG(!UIFonts::Define("x", {kArabic, ""}), "and no file of no name");
    CHECK_MSG(UIFonts::Names().empty() && UIFonts::Files().empty(), "a refusal defines nothing");

    const uint32_t before = UIFonts::Generation();
    CHECK_MSG(UIFonts::Define("body", {kArabic, kJapanese}) && UIFonts::Define("arabic", {kArabic}), "two faces are defined");
    CHECK_MSG(UIFonts::Generation() != before, "and the generation, which a memo of measured text compares, moves");
    CHECK_MSG(UIFonts::Has("body") && UIFonts::Has("arabic") && !UIFonts::Has("nope") && !UIFonts::Has(""), "Has says which");
    CHECK_MSG((UIFonts::Names() == std::vector<std::string>{"arabic", "body"}), "Names are sorted, which is the order the Inspector lists them in");
    CHECK_MSG((UIFonts::Files() == std::vector<std::string>{kArabic, kJapanese}), "Files are in the order they were defined, each once");
    CHECK_MSG(UIFonts::MissingFiles().empty(), "and both are on disk");

    CHECK_MSG(UIFonts::Define("ghost", {"tests/fixtures/ui/fonts/no_such_face.ttf", kJapanese}), "a face with a file that is not there is still defined");
    CHECK_MSG((UIFonts::MissingFiles() == std::vector<std::string>{"tests/fixtures/ui/fonts/no_such_face.ttf"}), "and MissingFiles names exactly that file");

    // Defined again, a face is REPLACED (and queued to be rebuilt): the old files are no longer the face's.
    CHECK_MSG(UIFonts::Define("ghost", {kJapanese}) && UIFonts::MissingFiles().empty(), "a name defined again replaces its files");
    CHECK_MSG(UIFonts::Names().size() == 3, "and is still one name");

    // Nothing needs a context to be queued, and nothing is built without one.
    const uint32_t queued = UIFonts::Generation();
    UIFonts::FlushPending();
    CHECK_MSG(UIFonts::Generation() == queued && UIFonts::Resolve("body") == nullptr, "with no ImGui context a flush builds nothing and Resolve answers nothing");

    // Files follow the order the faces were DEFINED in, not the order of their names.
    UIFonts::Reset();
    CHECK_MSG(UIFonts::Define("zeta", {kJapanese}) && UIFonts::Define("alpha", {kArabic}), "two faces are defined, the later one first by name");
    CHECK_MSG((UIFonts::Files() == std::vector<std::string>{kJapanese, kArabic}), "Files lists them as they were defined, not alphabetically by face");
    // A folder is not a font file.
    const fs::path folder = scratch() / "afolder";
    std::error_code made;
    fs::create_directories(folder, made);
    CHECK_MSG(UIFonts::Define("folder", {folder.generic_string()}) && UIFonts::MissingFiles() == std::vector<std::string>{folder.generic_string()},
              "a face file that is a folder is missing, not present");
    fs::remove_all(scratch());

    // (a table is loaded first: with none, "Reset forgets the table" would hold of anything)
    CHECK_MSG(UIFonts::LoadTable(kTable).ok && UIFonts::TablePath() == kTable, "a table is loaded, and remembered");
    const uint32_t beforeReset = UIFonts::Generation();
    UIFonts::Reset();
    CHECK_MSG(UIFonts::Names().empty() && UIFonts::TablePath().empty(), "Reset forgets every face and the table");
    CHECK_MSG(UIFonts::Generation() != beforeReset, "and moves the generation, so a memo of text measured in a face that is gone is not kept");
    // Nothing of the old faces is built for a context that comes after the Reset: a flush leaves no ghost behind.
    CHECK_MSG(UIFonts::Define("one", {kArabic}), "a face is defined, and built");
    {
        HeadlessImGui imgui;
        UIFonts::FlushPending();
        CHECK_MSG(UIFonts::Resolve("one") != nullptr, "into a context");
    }
    UIFonts::Reset();
    UIFonts::Define("two", {kJapanese});
    {
        HeadlessImGui imgui;
        UIFonts::FlushPending();
        CHECK_MSG((UIFonts::Names() == std::vector<std::string>{"two"}) && UIFonts::Resolve("one") == nullptr && UIFonts::Resolve("two") != nullptr,
                  "after a Reset only the faces defined since exist, and the flush made no ghost of the old one");
    }
    UIFonts::Reset();
}

static void testTheFixtureTableLoadsRelativeToItsOwnFolder() {
    UIFonts::Reset();
    const UIFonts::TableResult table = UIFonts::LoadTable(kTable);
    CHECK_MSG(table.ok && table.faces == 3 && table.message.empty(), "the table loads: " + table.message);
    CHECK_MSG(UIFonts::TablePath() == kTable, "its path is remembered as given");
    CHECK_MSG((UIFonts::Names() == std::vector<std::string>{"arabic", "body", "japanese"}), "with the faces it names");
    CHECK_MSG((UIFonts::Files() == std::vector<std::string>{kArabic, kJapanese}), "whose files are relative to the table's own folder, not to the working directory");
    CHECK_MSG(UIFonts::MissingFiles().empty(), "and are there");

    // An absolute file name is kept as it is, and a table moved elsewhere takes its folder's meaning with it.
    const fs::path dir = scratch() / "table";
    fs::remove_all(scratch());
    write(dir / "faces" / "Own.ttf", "x");
    const std::string absolute = (fs::absolute(kArabic)).generic_string();
    write(dir / "t.json", "{\"Fonts\": {\"local\": [\"faces/Own.ttf\"], \"abs\": [\"" + absolute + "\"]}}");
    UIFonts::Reset();
    CHECK_MSG(UIFonts::LoadTable((dir / "t.json").generic_string()).ok, "a table in another folder loads");
    const std::vector<std::string> files = UIFonts::Files();
    CHECK_MSG(std::find(files.begin(), files.end(), (dir / "faces" / "Own.ttf").generic_string()) != files.end(), "its relative file is under its own folder");
    CHECK_MSG(std::find(files.begin(), files.end(), absolute) != files.end(), "its absolute one is as written");
    UIFonts::Reset();
    fs::remove_all(scratch());
}

static void testATableThatIsWrongIsRefusedWithItsReasonAndKeepsWhatWasGood() {
    const fs::path dir = scratch() / "bad";
    fs::remove_all(scratch());
    const auto attempt = [&](const std::string& name, const std::string& text) {
        UIFonts::Reset();
        write(dir / name, text);
        return UIFonts::LoadTable((dir / name).generic_string());
    };
    UIFonts::TableResult result = UIFonts::LoadTable((dir / "absent.json").generic_string());
    CHECK_MSG(!result.ok && result.message.find("cannot be opened") != std::string::npos && result.message.find("absent.json") != std::string::npos,
              "a table that is not there is refused and named: " + result.message);
    result = attempt("garbage.json", "not json at all {");
    CHECK_MSG(!result.ok && result.message.find("not a JSON object") != std::string::npos, "so is one that is not JSON: " + result.message);
    result = attempt("truncated.json", "{\"Fonts\": {\"a\": [");
    CHECK_MSG(!result.ok && result.message.find("not a JSON object: ") != std::string::npos && result.message.back() != ' ' && result.message.back() != ':',
              "and the parser's own reason follows it: " + result.message);
    result = attempt("array.json", "[1, 2]");
    CHECK_MSG(!result.ok && result.message.find("not a JSON object") != std::string::npos, "or not an object: " + result.message);
    result = attempt("nofonts.json", "{\"Other\": {}}");
    CHECK_MSG(!result.ok && result.message.find("\"Fonts\"") != std::string::npos, "one without a Fonts object says so: " + result.message);
    result = attempt("fontsarray.json", "{\"Fonts\": []}");
    CHECK_MSG(!result.ok && result.message.find("\"Fonts\"") != std::string::npos, "and Fonts must be an object: " + result.message);

    for (const char* body : {"\"b_bad\": \"face.ttf\"", "\"b_bad\": []", "\"b_bad\": [1]", "\"b_bad\": [\"\"]", "\"b_bad\": [\"ok.ttf\", 7]"}) {
        result = attempt("badface.json", std::string("{\"Fonts\": {\"a_good\": [\"ok.ttf\"], ") + body + "}}");
        CHECK_MSG(!result.ok && result.message.find("'b_bad'") != std::string::npos, std::string("a face that is not a non-empty list of file names is refused by name (") + body + "): " + result.message);
        CHECK_MSG(UIFonts::Has("a_good") && !UIFonts::Has("b_bad"), "the face before it is kept and it defines nothing");
    }
    result = attempt("noname.json", "{\"Fonts\": {\"a_good\": [\"ok.ttf\"], \"\": [\"ok.ttf\"]}}");
    CHECK_MSG(!result.ok && result.message.find("no name") != std::string::npos && UIFonts::Names().empty(),
              "a face with no name is refused, not skipped, and says so: " + result.message);
    UIFonts::Reset();
    fs::remove_all(scratch());
}

// --- built into a context --------------------------------------------------------------------------------------------------------------------------------------

static void testFlushBuildsTheFacesAndLeavesTheDefaultFontFirst() {
    defineTheFixtureFaces();
    HeadlessImGui imgui;
    ImGuiIO& io = ImGui::GetIO();
    CHECK_MSG(UIFonts::Resolve("body") == nullptr, "before the flush nothing is built");

    const uint32_t queued = UIFonts::Generation();
    UIFonts::FlushPending();
    CHECK_MSG(UIFonts::Generation() != queued, "the flush moves the generation");
    ImFont* body = UIFonts::Resolve("body");
    ImFont* arabic = UIFonts::Resolve("arabic");
    ImFont* japanese = UIFonts::Resolve("japanese");
    CHECK_MSG(body != nullptr && arabic != nullptr && japanese != nullptr && body != arabic && body != japanese && arabic != japanese, "each face is a font of its own");
    CHECK_MSG(io.Fonts->Fonts.Size == 4 && io.Fonts->Fonts[0] != body && io.Fonts->Fonts[0] != arabic && io.Fonts->Fonts[0] != japanese,
              "and the ImGui default font is still the first of the atlas, added once (" + std::to_string(io.Fonts->Fonts.Size) + " fonts: it and the three faces)");
    int ours = 0, owned = 0;
    for (const ImFontConfig& source : io.Fonts->Sources) {
        if (std::string(source.Name).find("Fixture") == std::string::npos) continue;
        ++ours;
        if (source.FontDataOwnedByAtlas) ++owned;
    }
    CHECK_MSG(ours == 4 && owned == ours, "each of the four files of the three faces is handed to the atlas to own and free (" + std::to_string(owned) + " of " + std::to_string(ours) + ")");

    CHECK_MSG(UIFonts::Resolve("") == nullptr && UIFonts::Resolve("nope") == nullptr, "an empty name and an unknown one answer nothing: the caller uses the default");
    const uint32_t built = UIFonts::Generation();
    UIFonts::FlushPending();
    CHECK_MSG(UIFonts::Generation() == built && UIFonts::Resolve("body") == body, "a second flush with nothing queued builds nothing and changes no pointer");

    // A face defined later is built by the next flush and leaves the others as they were.
    CHECK_MSG(UIFonts::Define("later", {kJapanese}) && UIFonts::Resolve("later") == nullptr, "a face defined after the first flush waits for the next");
    UIFonts::FlushPending();
    CHECK_MSG(UIFonts::Resolve("later") != nullptr && UIFonts::Resolve("body") == body, "and is there after it");
    UIFonts::Reset();
}

static void testFontFallbackServesEachScriptFromItsFace() {
    defineTheFixtureFaces();
    HeadlessImGui imgui;
    UIFonts::FlushPending();
    ImFont* body = UIFonts::Resolve("body");
    ImFont* arabic = UIFonts::Resolve("arabic");
    ImFont* japanese = UIFonts::Resolve("japanese");
    CHECK_MSG(body != nullptr && arabic != nullptr && japanese != nullptr, "the three faces are built");
    if (body == nullptr || arabic == nullptr || japanese == nullptr) return;

    // The facts of the files: what each face holds.
    CHECK_MSG(arabic->IsGlyphInFont(0xFE8D) && arabic->IsGlyphInFont(0x0627) && arabic->IsGlyphInFont(0xFEFB) && arabic->IsGlyphInFont('A') && arabic->IsGlyphInFont(0x2026),
              "the Arabic face has Arabic (both the letters and the presentation forms), Latin and the ellipsis");
    CHECK_MSG(!arabic->IsGlyphInFont(0x3042) && !arabic->IsGlyphInFont(0x4E00) && !arabic->IsGlyphInFont(0x05D0), "and no kana, no ideograph and no Hebrew");
    CHECK_MSG(japanese->IsGlyphInFont(0x3042) && japanese->IsGlyphInFont(0x30AB) && japanese->IsGlyphInFont(0x4E00) && japanese->IsGlyphInFont('A') && japanese->IsGlyphInFont(0x300D),
              "the Japanese face has kana, ideographs, Latin and a closing bracket");
    CHECK_MSG(!japanese->IsGlyphInFont(0xFE8D) && !japanese->IsGlyphInFont(0x0627) && !japanese->IsGlyphInFont(0x2026), "and no Arabic and no ellipsis");

    // And the chain: the face made of both serves each script from the file that has it.
    CHECK_MSG(body->IsGlyphInFont(0xFE8D) && body->IsGlyphInFont(0x0627) && body->IsGlyphInFont(0x3042) && body->IsGlyphInFont(0x4E00) && body->IsGlyphInFont('A') && body->IsGlyphInFont(0x2026),
              "a face of two files has every script of either");
    CHECK_MSG(!body->IsGlyphInFont(0x05D0), "and only those");

    // The advance a glyph is drawn with comes from the file that served it.
    const float kana = body->CalcTextSizeA(40.0f, 10000.0f, 0.0f, "\xE3\x81\x82").x;
    CHECK_MSG(kana > 0.0f && kana == japanese->CalcTextSizeA(40.0f, 10000.0f, 0.0f, "\xE3\x81\x82").x, "a kana in the merged face is the Japanese face's own, as wide as there");
    const float alef = body->CalcTextSizeA(40.0f, 10000.0f, 0.0f, "\xEF\xBA\x8D").x;
    CHECK_MSG(alef > 0.0f && alef == arabic->CalcTextSizeA(40.0f, 10000.0f, 0.0f, "\xEF\xBA\x8D").x, "and an Arabic letter is the Arabic face's");
    UIFonts::Reset();
}

// A face defined again after it was built is built again, from its new files, and the old font is left unreferenced in the atlas.
static void testAFaceDefinedAgainAfterItWasBuiltIsBuiltAgain() {
    UIFonts::Reset();
    HeadlessImGui imgui;
    CHECK_MSG(UIFonts::Define("swap", {kArabic}), "a face is defined");
    UIFonts::FlushPending();
    ImFont* first = UIFonts::Resolve("swap");
    CHECK_MSG(first != nullptr && first->IsGlyphInFont(0xFE8D) && !first->IsGlyphInFont(0x3042), "and built from the Arabic file");
    CHECK_MSG(UIFonts::Define("swap", {kJapanese}), "it is defined again with another file");
    CHECK_MSG(UIFonts::Resolve("swap") == nullptr, "which is not built yet, so the stale font is not handed out in the meantime");
    UIFonts::FlushPending();
    ImFont* second = UIFonts::Resolve("swap");
    CHECK_MSG(second != nullptr && second != first && second->IsGlyphInFont(0x3042) && !second->IsGlyphInFont(0xFE8D), "and the next flush builds it from the new file");
    UIFonts::Reset();
}

// Two contexts alive at once: the faces are built into whichever is current when a flush runs, and only a context that is destroyed forgets them.
static ImGuiContext* makeContext() {
    ImGuiContext* context = ImGui::CreateContext();
    ImGui::SetCurrentContext(context);   // (CreateContext keeps the previous context current when there is one)
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(1920.0f, 1080.0f);
    io.DeltaTime = 1.0f / 60.0f;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.IniFilename = nullptr;
    return context;
}

static void testTwoLiveContextsEachGetTheFacesAndOnlyADestroyedOneForgetsThem() {
    defineTheFixtureFaces();
    ImGuiContext* a = makeContext();
    UIFonts::FlushPending();
    ImFont* inA = UIFonts::Resolve("body");
    CHECK_MSG(inA != nullptr, "the faces are built into the first context");
    ImGuiContext* b = makeContext();
    CHECK_MSG(UIFonts::Resolve("body") == nullptr, "a context that has had no flush has no faces, whatever another one has");
    UIFonts::FlushPending();
    ImFont* inB = UIFonts::Resolve("body");
    CHECK_MSG(inB != nullptr && inB != inA && inB->IsGlyphInFont(0x3042), "the next flush builds them again into the second, one font of its own");
    ImGui::SetCurrentContext(a);
    CHECK_MSG(UIFonts::Resolve("body") == nullptr, "and the first, current again, is handed no pointer into the second");
    ImGui::DestroyContext(a);   // current is now none
    ImGui::SetCurrentContext(b);
    CHECK_MSG(UIFonts::Resolve("body") == inB, "the first context's end leaves what was built into the second as it was");
    ImGui::DestroyContext(b);
    UIFonts::Reset();
}

// The hook that forgets a context is added to a context ONCE, not at every flush (a flush runs every frame of a game for as long as it runs).
static void testTheShutdownHookIsAddedOnceAndNotAtEveryFlush() {
    defineTheFixtureFaces();
    {
        HeadlessImGui imgui;
        ImGuiContext* context = ImGui::GetCurrentContext();
        const int before = context->Hooks.Size;
        UIFonts::FlushPending();
        const int after = context->Hooks.Size;
        for (int frame = 0; frame < 5; ++frame) {
            UIFonts::FlushPending();
            ImGui::GetIO().DisplaySize = ImVec2(1920.0f, 1080.0f);
        }
        CHECK_MSG(after == before + 1, "the first flush hooks the context's end (" + std::to_string(before) + " hooks before, " + std::to_string(after) + " after)");
        CHECK_MSG(context->Hooks.Size == after, "and five more flushes add nothing (" + std::to_string(context->Hooks.Size) + ")");
    }
    UIFonts::Reset();
}

// A file that is not a font never reaches ImGui's loader (stb_truetype reads a table directory of whatever bytes it is given, and a text file has a lot of them): counted
// at ImGui's own allocator, which the flush calls for exactly the bytes it hands to the atlas. Each size watched is one file's, so a case that names its size says which
// of them was copied.
static std::set<size_t> g_watchedSizes;
static std::map<size_t, int> g_hitsBySize;
static ImGuiMemAllocFunc g_innerAlloc = nullptr;
static ImGuiMemFreeFunc g_innerFree = nullptr;
static void* g_innerUser = nullptr;
static void* countingAlloc(size_t size, void*) {
    if (g_watchedSizes.count(size) != 0) ++g_hitsBySize[size];
    return g_innerAlloc(size, g_innerUser);
}
static void countingFree(void* pointer, void*) {
    g_innerFree(pointer, g_innerUser);
}

// Builds the faces already defined into a fresh context with the allocator counting the sizes in `sizes`, and answers how many times each was asked for.
static std::map<size_t, int> flushCountingAllocationsOf(const std::set<size_t>& sizes) {
    ImGui::GetAllocatorFunctions(&g_innerAlloc, &g_innerFree, &g_innerUser);
    ImGui::SetAllocatorFunctions(&countingAlloc, &countingFree, nullptr);
    g_watchedSizes = sizes;
    g_hitsBySize.clear();
    {
        HeadlessImGui imgui;
        UIFonts::FlushPending();
    }
    ImGui::SetAllocatorFunctions(g_innerAlloc, g_innerFree, g_innerUser);
    g_watchedSizes.clear();
    return g_hitsBySize;
}

static void testAFileThatIsNotAFontIsNeverHandedToImGui() {
    UIFonts::Reset();
    const fs::path dir = scratch() / "handed";
    fs::remove_all(scratch());
    constexpr size_t kJunkSize = 7331;   // a size no ImGui allocation of a headless context is
    write(dir / "junk.ttf", std::string(kJunkSize, 'x'));
    // The control, in the same run: a whole font IS copied for ImGui, so the count can see an allocation of that size at all. (It is a copy of a real fixture, padded to a
    // size of its own, so that no other allocation is of it.)
    std::string real = readAll(kJapanese);
    real.append(5, '\0');
    write(dir / "real_font.ttf", real);
    CHECK_MSG(UIFonts::Define("junky", {(dir / "junk.ttf").generic_string(), kJapanese}), "a face whose first file is text and whose second is a font");
    const std::map<size_t, int> text = flushCountingAllocationsOf({kJunkSize});
    {
        HeadlessImGui imgui;
        UIFonts::FlushPending();
        CHECK_MSG(UIFonts::Resolve("junky") != nullptr && UIFonts::Resolve("junky")->IsGlyphInFont(0x3042), "the face is built from the font that is a font");
    }
    const int textHits = text.count(kJunkSize) != 0 ? text.at(kJunkSize) : 0;
    UIFonts::Reset();
    CHECK_MSG(UIFonts::Define("real_looking", {(dir / "real_font.ttf").generic_string()}), "a whole font is defined");
    const std::map<size_t, int> whole = flushCountingAllocationsOf({real.size()});
    const int lookingHits = whole.count(real.size()) != 0 ? whole.at(real.size()) : 0;
    CHECK_MSG(textHits == 0, "a text file is never copied for ImGui to read (" + std::to_string(textHits) + " allocations of its size)");
    CHECK_MSG(lookingHits >= 1, "the control: a whole font is (" + std::to_string(lookingHits) + ")");
    fs::remove_all(scratch());
    UIFonts::Reset();
}

static void testAFaceIsRebuiltIntoANewContextAndANewContextStartsWithNone() {
    defineTheFixtureFaces();
    ImFont* first = nullptr;
    {
        HeadlessImGui one;
        UIFonts::FlushPending();
        first = UIFonts::Resolve("body");
        CHECK_MSG(first != nullptr, "built into the first context");
    }
    // Context after context, one at a time: each is made where the last one was (an allocator hands back what was just freed), each must be hooked afresh and each must
    // start with no face and be built from the table. A context that was not hooked would leave its address believed built for the one after it.
    for (int generation = 0; generation < 4; ++generation) {
        HeadlessImGui next;
        CHECK_MSG(UIFonts::Resolve("body") == nullptr, "a pointer into the context that was destroyed is never handed to the next one (context " + std::to_string(generation + 2) + ")");
        UIFonts::FlushPending();
        ImFont* built = UIFonts::Resolve("body");
        CHECK_MSG(built != nullptr && built->IsGlyphInFont(0x3042), "the faces are built again into the new context, from the same table (context " + std::to_string(generation + 2) + ")");
    }
    UIFonts::Reset();
}

static void testAFileThatCannotBeUsedIsSaidOnceAndTheFaceIsBuiltFromTheRest() {
    UIFonts::Reset();
    const fs::path dir = scratch() / "files";
    fs::remove_all(scratch());
    write(dir / "text.ttf", "this is a text file somebody saved as .ttf, and the right length to be mistaken for something");
    write(dir / "empty.ttf", "");
    const std::string absent = (dir / "absent.ttf").generic_string();
    CHECK_MSG(UIFonts::Define("holey", {absent, kJapanese}) && UIFonts::Define("hollow", {absent}) && UIFonts::Define("texty", {(dir / "text.ttf").generic_string(), kArabic}) &&
                  UIFonts::Define("blank", {(dir / "empty.ttf").generic_string()}),
              "four faces with files that cannot be used are defined");
    Log::Clear();
    {
        HeadlessImGui imgui;
        UIFonts::FlushPending();
        CHECK_MSG(UIFonts::Resolve("holey") != nullptr && UIFonts::Resolve("holey")->IsGlyphInFont(0x3042), "a face whose first file is missing is built from the one that is there");
        CHECK_MSG(UIFonts::Resolve("hollow") == nullptr, "a face none of whose files can be used is no face: the caller draws with the default font");
        CHECK_MSG(UIFonts::Resolve("blank") == nullptr, "an empty file is no font");
        ImFont* texty = UIFonts::Resolve("texty");
        CHECK_MSG(texty != nullptr && texty->IsGlyphInFont(0xFE8D), "a text file is turned away before ImGui sees it, and the face is built from the font after it");
    }
    {
        HeadlessImGui again;   // the next context asks again, and the log does not repeat itself
        UIFonts::FlushPending();
        CHECK_MSG(UIFonts::Resolve("holey") != nullptr, "the faces are built into the next context too");
    }
    int saidAbsent = 0, saidText = 0, saidEmpty = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.level != Log::Level::Error || entry.category != "UIFonts") continue;
        if (entry.message.find(absent) != std::string::npos) ++saidAbsent;
        if (entry.message.find("text.ttf") != std::string::npos && entry.message.find("is not a font file") != std::string::npos) ++saidText;
        if (entry.message.find("empty.ttf") != std::string::npos) ++saidEmpty;
    }
    CHECK_MSG(saidAbsent == 1, "a missing file is one log line, however many faces and contexts name it (" + std::to_string(saidAbsent) + ")");
    CHECK_MSG(saidText == 1 && saidEmpty == 1, "so is a file that is not a font and one that is empty");
    // A Reset starts the telling over: the same file named by a face defined after it is said again.
    UIFonts::Reset();
    CHECK_MSG(UIFonts::Define("hollow", {absent}), "a face naming the missing file is defined again after a Reset");
    {
        HeadlessImGui third;
        UIFonts::FlushPending();
    }
    CHECK_MSG(errorsAbout(absent, "cannot be read") == 2, "and the missing file is said once more (" + std::to_string(errorsAbout(absent, "cannot be read")) + " in all)");
    UIFonts::Reset();
    fs::remove_all(scratch());
}

// --- byte-level helpers for the font files below ---------------------------------------------------------------------------------------------------------------

namespace {

uint32_t be16At(const std::string& bytes, size_t at) {
    return (uint32_t(uint8_t(bytes[at])) << 8) | uint32_t(uint8_t(bytes[at + 1]));
}
uint32_t be32At(const std::string& bytes, size_t at) {
    return (be16At(bytes, at) << 16) | be16At(bytes, at + 2);
}
void put16(std::string& bytes, size_t at, uint32_t value) {
    bytes[at] = char(value >> 8);
    bytes[at + 1] = char(value);
}
void put32(std::string& bytes, size_t at, uint32_t value) {
    put16(bytes, at, value >> 16);
    put16(bytes, at + 2, value & 0xFFFFu);
}
// The 16-byte directory record of `tag` in the font that starts at `start`: tag, checksum, offset, length. npos when it has none.
size_t recordOf(const std::string& font, size_t start, const char* tag) {
    const uint32_t count = be16At(font, start + 4);
    for (uint32_t i = 0; i < count; ++i) {
        const size_t record = start + 12 + 16 * size_t(i);
        if (font.compare(record, 4, tag, 4) == 0) return record;
    }
    return std::string::npos;
}
// A collection of the one font `font` whose table directory is the LAST thing in the file, behind its tables: a layout a tool is free to write, and the one in which the
// directory ends on the very byte the file does. (A table's offset is from the start of the FILE, so each is moved and its record written again.)
std::string collectionWithTheDirectoryLast(const std::string& font) {
    const uint32_t tables = be16At(font, 4);
    std::string body;
    std::vector<uint32_t> offsets(tables);
    for (uint32_t i = 0; i < tables; ++i) {
        const size_t record = 12 + 16 * size_t(i);
        offsets[i] = uint32_t(16 + body.size());
        body += font.substr(be32At(font, record + 8), be32At(font, record + 12));
        body.append((4 - body.size() % 4) % 4, '\0');
    }
    const size_t start = 16 + body.size();
    std::string out(start + 12 + 16 * size_t(tables), '\0');
    out.replace(0, 4, "ttcf");
    put32(out, 4, 0x00010000u);
    put32(out, 8, 1);
    put32(out, 12, uint32_t(start));
    out.replace(16, body.size(), body);
    out.replace(start, 12, font.substr(0, 12));
    for (uint32_t i = 0; i < tables; ++i) {
        const size_t record = start + 12 + 16 * size_t(i);
        out.replace(record, 16, font.substr(12 + 16 * size_t(i), 16));
        put32(out, record + 8, offsets[i]);
    }
    return out;
}

} // namespace

// What a font file starts with, and what its table directory says, is how a file that is not one is told apart before ImGui's loader (which asserts on it, and which
// reads the buffer it is given without asking how long it is) sees it: TrueType, OpenType with CFF outlines (the form Noto's CJK faces ship in), an old Mac TrueType and a
// collection. Each of the four is let through; a web font and a text file are not, and nor is one that has the right first bytes and nothing behind them.
static void testEveryKindOfFontFileIsLetThroughAndOnlyThose() {
    UIFonts::Reset();
    const fs::path dir = scratch() / "kinds";
    fs::remove_all(scratch());
    std::string macTrue = readAll(kArabic);
    CHECK_MSG(macTrue.size() > 1000 && macTrue.compare(0, 4, std::string("\0\1\0\0", 4)) == 0, "the Arabic fixture is a TrueType file (the test patches a copy of it)");
    macTrue.replace(0, 4, "true");
    write(dir / "mac_true.ttf", macTrue);
    write(dir / "web_font.woff", std::string("wOFF") + std::string(200, '\x11'));
    // Zeros behind the tag: a file of the right first bytes, longer than any font header, that holds no tables at all.
    const std::string junk(200, '\0');
    write(dir / "otto_nothing_behind.otf", "OTTO" + junk);
    write(dir / "true_nothing_behind.ttf", "true" + junk);
    write(dir / "ttcf_nothing_behind.ttc", "ttcf" + junk);
    write(dir / "plain_nothing_behind.ttf", std::string("\0\1\0\0", 4) + junk);
    const auto in = [&dir](const char* name) { return (dir / name).generic_string(); };
    CHECK_MSG(UIFonts::Define("cff", {kOpenType}) && UIFonts::Define("collection", {kCollection}) && UIFonts::Define("mac", {in("mac_true.ttf")}) &&
                  UIFonts::Define("web", {in("web_font.woff")}) && UIFonts::Define("ottoOnly", {in("otto_nothing_behind.otf")}) && UIFonts::Define("trueOnly", {in("true_nothing_behind.ttf")}) &&
                  UIFonts::Define("ttcfOnly", {in("ttcf_nothing_behind.ttc")}) && UIFonts::Define("plainOnly", {in("plain_nothing_behind.ttf")}),
              "eight faces are defined, one for each kind of file");
    // A collection of the second version (stb_truetype reads both), and a font whose LAST table of a name is a short one: the first of a name is the one that is read.
    std::string collectionTwo = readAll(kCollection);
    put32(collectionTwo, 4, 0x00020000u);
    write(dir / "collection_v2.ttc", collectionTwo);
    std::string secondHeadShort = readAll(kArabic);
    {
        const size_t last = recordOf(secondHeadShort, 0, "post");
        secondHeadShort.replace(last, 4, "head");
        put32(secondHeadShort, last + 12, 2);
    }
    write(dir / "second_head_short.ttf", secondHeadShort);
    CHECK_MSG(UIFonts::Define("collectionTwo", {in("collection_v2.ttc")}) && UIFonts::Define("secondHead", {in("second_head_short.ttf")}), "a collection of version 2 and a font with a short second 'head' are defined");
    // The two places a file may end exactly where a structure of it does: a list of fonts that fills the file to its last byte (the first font lies inside the list, whose later
    // entries are then that font's own bytes, which nothing reads), and a table directory that is the file's last bytes. Neither is past the end.
    std::string listToTheEdge = readAll(kCollection);
    CHECK_MSG((listToTheEdge.size() - 12) % 4 == 0, "the collection fixture's size leaves a whole number of four-byte entries behind its header");
    put32(listToTheEdge, 8, uint32_t((listToTheEdge.size() - 12) / 4));
    write(dir / "collection_list_to_edge.ttc", listToTheEdge);
    const std::string directoryLast = collectionWithTheDirectoryLast(readAll(kArabic));
    {
        const size_t at = be32At(directoryLast, 12);
        CHECK_MSG(at > 16 && at + 12 + 16 * size_t(be16At(directoryLast, at + 4)) == directoryLast.size(), "the collection made of the Arabic font with its directory last ends on its directory");
    }
    write(dir / "collection_directory_last.ttc", directoryLast);
    CHECK_MSG(UIFonts::Define("listToEdge", {in("collection_list_to_edge.ttc")}) && UIFonts::Define("directoryLast", {in("collection_directory_last.ttc")}), "a collection whose list fills the file and one whose directory is its last bytes are defined");
    write(dir / "short.ttf", std::string("\0\1\0\0", 4) + std::string(4, '\0'));   // the right first four bytes and eight in all
    CHECK_MSG(UIFonts::Define("shortOnly", {in("short.ttf")}), "and a ninth, of eight bytes with a TrueType tag");
    Log::Clear();
    {
        HeadlessImGui imgui;
        UIFonts::FlushPending();
        CHECK_MSG(UIFonts::Resolve("shortOnly") == nullptr && errorsAbout("short.ttf", "is not a font file") == 1, "a file too short to hold a font's header is not one, whatever it starts with");
        ImFont* cff = UIFonts::Resolve("cff");
        CHECK_MSG(cff != nullptr && cff->IsGlyphInFont('A') && !cff->IsGlyphInFont(0x3042), "an OpenType file with CFF outlines is a face, with the glyphs it has");
        ImFont* collection = UIFonts::Resolve("collection");
        CHECK_MSG(collection != nullptr && collection->IsGlyphInFont('A') && collection->IsGlyphInFont('B'), "a collection is a face, made of its first font");
        ImFont* mac = UIFonts::Resolve("mac");
        CHECK_MSG(mac != nullptr && mac->IsGlyphInFont(0xFE8D), "a TrueType file of the old Mac kind is a face");
        ImFont* collectionTwo = UIFonts::Resolve("collectionTwo");
        CHECK_MSG(collectionTwo != nullptr && collectionTwo->IsGlyphInFont('A'), "a collection of version 2.0 is a face too");
        ImFont* listToEdge = UIFonts::Resolve("listToEdge");
        CHECK_MSG(listToEdge != nullptr && listToEdge->IsGlyphInFont('A'), "a collection whose list of fonts ends on the last byte of the file is a face");
        ImFont* directoryLast = UIFonts::Resolve("directoryLast");
        CHECK_MSG(directoryLast != nullptr && directoryLast->IsGlyphInFont(0xFE8D), "a font whose table directory ends on the last byte of the file is a face");
        CHECK_MSG(errorsAbout("collection_list_to_edge.ttc", "is not a font") == 0 && errorsAbout("collection_directory_last.ttc", "is not a font") == 0, "and neither is said to be anything else");
        ImFont* secondHead = UIFonts::Resolve("secondHead");
        CHECK_MSG(secondHead != nullptr && secondHead->IsGlyphInFont(0xFE8D), "a second table of a name that is already there is not the one stb_truetype reads, so it is not held to a length");
        CHECK_MSG(UIFonts::Resolve("web") == nullptr && errorsAbout("web_font.woff", "is not a font file") == 1 && errorsAbout("web_font.woff", "does not start like a font") == 1,
                  "a web font is turned away by name before ImGui sees it, for not starting like a font (and not for what its table directory would say if it were read as one)");
        for (const char* name : {"ottoOnly", "trueOnly", "ttcfOnly", "plainOnly"}) {
            CHECK_MSG(UIFonts::Resolve(name) == nullptr, std::string("a file that starts like a font and holds nothing is no face: ") + name);
        }
        const char* names[] = {"otto_nothing_behind.otf", "true_nothing_behind.ttf", "ttcf_nothing_behind.ttc", "plain_nothing_behind.ttf"};
        for (const char* name : names) {
            CHECK_MSG(errorsAbout(name, "is not a font file") == 1, std::string("the right first bytes and nothing behind them are turned away here, said once, by name: ") + name);
            CHECK_MSG(errorsAbout(name, "is not a font ImGui can read") == 0, std::string("and never reach ImGui's loader: ") + name);
        }
    }
    {
        HeadlessImGui again;   // the next context asks again, and the log does not repeat itself
        UIFonts::FlushPending();
        CHECK_MSG(UIFonts::Resolve("cff") != nullptr && errorsAbout("otto_nothing_behind.otf", "is not a font file") == 1 && errorsAbout("web_font.woff", "is not a font file") == 1,
                  "the faces are built into the next context too, and what was turned away is not said again");
    }
    UIFonts::Reset();
    fs::remove_all(scratch());
}

// --- a font file that is cut short or damaged (S13 review pass) ----------------------------------------------------------------------------------------------------


// A file that is half there is the one a person actually meets (a copy that was interrupted, a download that stopped), and stb_truetype reads past the end of the buffer
// it is handed for one: the table directory says where the tables are and nothing checks it. Each file below starts like a font, and each is turned away BEFORE ImGui's
// loader, by name and with the reason, and is never copied for it (counted at ImGui's allocator, each file at a size of its own).
static void testAFontFileThatIsCutShortOrDamagedIsRefusedByNameAndNeverReachesImGui() {
    UIFonts::Reset();
    fs::remove_all(scratch());
    const fs::path dir = scratch() / "damaged";
    const std::string whole = readAll(kArabic);
    const std::string collection = readAll(kCollection);
    CHECK_MSG(whole.size() == 36044 && collection.size() == 12052, "the fixtures are the files this test damages");

    struct Damaged {
        std::string file;
        std::string bytes;
        std::string says;
    };
    std::vector<Damaged> cases;
    // Cut short, at every place a copy can stop: inside the directory, just after it, in the first table, half way, and one table short of the end.
    for (const size_t keep : {size_t(101), size_t(150), size_t(300), size_t(1000), size_t(5000), whole.size() / 2, size_t(33300)}) {
        cases.push_back({"cut_" + std::to_string(keep) + ".ttf", whole.substr(0, keep), "runs past the end of the file"});
    }
    {   // a table count that no file could hold
        std::string bytes = whole;
        put16(bytes, 4, 0xFFFF);
        cases.push_back({"tables_ffff.ttf", bytes, "table directory runs past the end of the file"});
    }
    {   // a table whose length wraps a 32-bit sum: 2524 + 0xFFFFFFFF is 2523 in 32 bits, which is inside the file
        std::string bytes = whole;
        put32(bytes, recordOf(bytes, 0, "glyf") + 12, 0xFFFFFFFFu);
        cases.push_back({"glyf_wraps.ttf", bytes, "the 'glyf' table runs past the end of the file"});
    }
    {   // a table that starts beyond the file
        std::string bytes = whole;
        put32(bytes, recordOf(bytes, 0, "head") + 8, 0xFFFFFFF0u);
        cases.push_back({"head_beyond.ttf", bytes, "the 'head' table runs past the end of the file"});
    }
    for (const char* tag : {"cmap", "head", "hhea", "hmtx", "maxp", "loca"}) {
        std::string bytes = whole;
        bytes[recordOf(bytes, 0, tag) + 3] = 'X';   // 'cmaX': the table is there under a name nothing reads
        cases.push_back({std::string("no_") + tag + ".ttf", bytes, std::string("has no '") + tag + "' table"});
    }
    for (const char* tag : {"head", "hhea", "maxp"}) {
        std::string bytes = whole;
        put32(bytes, recordOf(bytes, 0, tag) + 12, 2);
        cases.push_back({std::string("short_") + tag + ".ttf", bytes, std::string("the '") + tag + "' table is too short"});
    }
    // One byte under what stb_truetype reads of each (54, 36 and 6 bytes), and at the length it reads exactly, which is a font.
    for (const auto& [tag, needed] : {std::pair<const char*, uint32_t>{"head", 54}, {"hhea", 36}, {"maxp", 6}}) {
        std::string bytes = whole;
        put32(bytes, recordOf(bytes, 0, tag) + 12, needed - 1);
        cases.push_back({std::string("short_by_one_") + tag + ".ttf", bytes, std::string("the '") + tag + "' table is too short"});
    }
    {   // a character map of three bytes that is the last three bytes of the file: its count of records is not inside the file at all, and is not read (a build with the
        // standard library's assertions on stops at the read if it is made; the file is not given a trailer, which would put the count back inside it)
        std::string bytes = whole + std::string(5000, '\0');
        const size_t record = recordOf(bytes, 0, "cmap");
        put32(bytes, record + 8, uint32_t(bytes.size() - 3));
        put32(bytes, record + 12, 3);
        cases.push_back({"cmap_at_the_end.ttf", bytes, "the 'cmap' table is too short"});
    }
    {   // a character map one byte short of its own list of records (a header of four bytes and eight for each record)
        std::string bytes = whole;
        const size_t record = recordOf(bytes, 0, "cmap");
        const uint32_t records = be16At(bytes, be32At(bytes, record + 8) + 2);
        put32(bytes, record + 12, 4 + 8 * records - 1);
        cases.push_back({"cmap_one_short.ttf", bytes, "the 'cmap' table is too short"});
    }
    {   // neither outlines nor a CFF table to find them in: 'glyf' under a name nothing reads, and no 'CFF ' table at all
        std::string bytes = whole;
        bytes[recordOf(bytes, 0, "glyf") + 3] = 'X';
        cases.push_back({"no_outlines.ttf", bytes, "has no 'CFF ' table"});
    }
    {   // the FIRST table of a name is the one stb_truetype reads, so it is the one that has to be long enough: the first record of the directory made a 'head' of two bytes
        std::string bytes = whole;
        const size_t first = 12;   // the record of the first table, GDEF in this file
        bytes.replace(first, 4, "head");
        put32(bytes, first + 12, 2);
        cases.push_back({"first_head_short.ttf", bytes, "the 'head' table is too short"});
    }
    {   // a table whose name is nothing a person can read is named with question marks and not with its bytes
        std::string bytes = whole;
        const size_t record = recordOf(bytes, 0, "gasp");
        bytes.replace(record, 4, std::string("\x01\x02\xFF\x7F", 4));
        put32(bytes, record + 12, 0xFFFFFFFFu);
        cases.push_back({"unreadable_tag.ttf", bytes, "the '\?\?\?\?' table runs past the end of the file"});
    }
    {   // a character map with more records than its table can hold
        std::string bytes = whole;
        put16(bytes, be32At(bytes, recordOf(bytes, 0, "cmap") + 8) + 2, 0x7FFF);
        cases.push_back({"cmap_records.ttf", bytes, "the 'cmap' table is too short"});
    }
    {   // a collection
        std::string none = collection;
        put32(none, 8, 0);
        cases.push_back({"ttc_no_fonts.ttc", none, "holds no font"});
        std::string many = collection;
        put32(many, 8, 0xFFFFFFFFu);
        cases.push_back({"ttc_many_fonts.ttc", many, "list of fonts runs past the end of the file"});
        std::string far = collection;
        put32(far, 12, 0x7FFFFFFFu);
        cases.push_back({"ttc_offset_far.ttc", far, "first font starts past the end of the file"});
        std::string edge = collection;
        put32(edge, 12, uint32_t(collection.size() - 4));
        cases.push_back({"ttc_offset_edge.ttc", edge, "first font starts past the end of the file"});
        std::string wraps = collection;
        put32(wraps, 12, 0xFFFFFFF8u);   // plus the 12 bytes of a font's header it is 4 in 32 bits, which is inside the file: a sum made in 32 bits would let it be read
        cases.push_back({"ttc_offset_wraps.ttc", wraps, "first font starts past the end of the file"});
        std::string header = collection.substr(0, collection.size() - 3);   // a size of its own, since a file that ends on the font's header is not given a trailer
        put32(header, 12, uint32_t(header.size() - 12));   // a font header that ends on the last byte: it is inside the file, and holds no table
        put32(header, header.size() - 12, 0x00010000u);
        put16(header, header.size() - 8, 0);
        cases.push_back({"ttc_header_at_end.ttc", header, "has no 'cmap' table"});
        std::string version = collection;
        put32(version, 4, 0x00030000u);
        cases.push_back({"ttc_version.ttc", version, "version"});
        std::string inner = collection;
        put32(inner, 20, 0x61626364u);   // 'abcd', where the first font's own tag is
        cases.push_back({"ttc_inner_tag.ttc", inner, "does not start like a font"});
        std::string tables = collection;
        put16(tables, 20 + 4, 0xFFFF);
        cases.push_back({"ttc_inner_tables.ttc", tables, "table directory runs past the end of the file"});
    }
    {   // the four tags, at a length ImGui refuses outright (it asserts on a font of 100 bytes or fewer) and at the lengths either side of it
        const char* tags[] = {"OTTO", "true", "ttcf"};
        for (const size_t length : {size_t(12), size_t(16), size_t(28), size_t(100)}) {
            for (const char* tag : tags) cases.push_back({std::string("tag_") + tag + "_" + std::to_string(length) + ".bin", std::string(tag) + std::string(length - 4, '\1'), "too short"});
            cases.push_back({"tag_plain_" + std::to_string(length) + ".bin", std::string("\0\1\0\0", 4) + std::string(length - 4, '\1'), "too short"});
        }
    }

    // Every file longer than a font header is written at a size of its own: a trailer of zeros after the last table is nothing to a reader of tables, and the size is how the
    // allocator count tells the files apart. (A file cut short, and the files whose structure ends on the file's last byte, ARE their sizes and are not given a trailer; a file of
    // 100 bytes or fewer is not counted at all, since ImGui's own small allocations are of those sizes.)
    std::set<size_t> sizes;
    size_t pad = 0;
    size_t counted = 0;
    for (Damaged& item : cases) {
        const bool isItsSize = item.file.rfind("cut_", 0) == 0 || item.file == "ttc_offset_edge.ttc" || item.file == "ttc_header_at_end.ttc" || item.file == "cmap_at_the_end.ttf";
        if (item.bytes.size() > 100) {
            ++counted;
            if (!isItsSize) {
                while (sizes.count(item.bytes.size() + pad) != 0 || item.bytes.size() + pad == whole.size()) ++pad;
                item.bytes.append(pad, '\0');
            }
            sizes.insert(item.bytes.size());
        }
        write(dir / item.file, item.bytes);
    }
    CHECK_MSG(sizes.size() == counted && sizes.count(whole.size()) == 0, "every damaged file longer than a header has a size of its own (" + std::to_string(sizes.size()) + " of " + std::to_string(counted) + ")");

    // The control, in the same run: the whole file IS copied for ImGui.
    write(dir / "whole.ttf", whole);
    CHECK_MSG(UIFonts::Define("whole", {(dir / "whole.ttf").generic_string()}), "the whole file is defined");
    for (const Damaged& item : cases) {
        CHECK_MSG(UIFonts::Define("face_" + item.file, {(dir / item.file).generic_string(), kJapanese}), "a face whose first file is damaged and whose second is a font: " + item.file);
    }
    // BEHIND a file that is a font, a damaged one is left out of the face, and the line says so: the face is not given up for it.
    write(dir / "fallback_cut.ttf", whole.substr(0, 400));
    CHECK_MSG(UIFonts::Define("withDamagedFallback", {kJapanese, (dir / "fallback_cut.ttf").generic_string()}), "a face whose first file is a font and whose second is cut short is defined");
    std::set<size_t> watched = sizes;
    watched.insert(whole.size());
    Log::Clear();
    const std::map<size_t, int> copied = flushCountingAllocationsOf(watched);
    {
        HeadlessImGui imgui;
        UIFonts::FlushPending();
        for (const Damaged& item : cases) {
            ImFont* face = UIFonts::Resolve("face_" + item.file);
            CHECK_MSG(face != nullptr && face->IsGlyphInFont(0x3042) && !face->IsGlyphInFont(0xFE8D), "the face is built from the font that is a font, and not from the damaged one: " + item.file);
            CHECK_MSG(errorsAbout(item.file, "is not a font file") == 1 && errorsAbout(item.file, item.says) == 1,
                      "a damaged file is refused by name, once, saying why ('" + item.says + "'): " + item.file);
            CHECK_MSG(errorsAbout(item.file, "is not a font ImGui can read") == 0, "and ImGui's loader is not the one that says no: " + item.file);
        }
        CHECK_MSG(UIFonts::Resolve("whole") != nullptr && UIFonts::Resolve("whole")->IsGlyphInFont(0xFE8D), "the whole file, in the same run, is a face");
        ImFont* withDamagedFallback = UIFonts::Resolve("withDamagedFallback");
        CHECK_MSG(withDamagedFallback != nullptr && withDamagedFallback->IsGlyphInFont(0x3042) && errorsAbout("fallback_cut.ttf", "is not a font file") == 1 && errorsAbout("fallback_cut.ttf", "the face is built without it") == 1,
                  "a damaged file behind a font is left out, and the line says the face is built without it");
        CHECK_MSG(errorsAbout("face_cut_300.ttf", "the face is built without it") == 0 && errorsAbout("cut_300.ttf", "the face is built without it") == 0, "and a damaged FIRST file does not say that, since there is no face to leave it out of yet");
    }
    int reachedImGui = 0;
    for (const Damaged& item : cases) {
        const auto found = copied.find(item.bytes.size());
        if (item.bytes.size() > 100 && found != copied.end() && found->second != 0) {
            ++reachedImGui;
            CHECK_MSG(false, "a damaged file was copied for ImGui to read: " + item.file);
        }
    }
    CHECK_MSG(reachedImGui == 0 && copied.count(whole.size()) != 0 && copied.at(whole.size()) >= 1, "none of them reached ImGui, and the control did (" + std::to_string(reachedImGui) + " did not)");
    UIFonts::Reset();
    fs::remove_all(scratch());
}

// A file the table directory accepts and stb_truetype will not open (its character map names no encoding it reads) is ImGui's to refuse, and ImGui reports that the way it
// reports a programming error: an assertion, which in a build with asserts on stops the process. It is a file, not a bug: it is said once, by name, and the face is built
// from the files that are fonts. The suites of a Debug tree are what holds this.
static void testAFileImGuiWillNotOpenIsRefusedWithALineAndNotAnAssertion() {
    UIFonts::Reset();
    fs::remove_all(scratch());
    const fs::path dir = scratch() / "refused";
    std::string unreadable = readAll(kArabic);
    {
        const size_t cmap = be32At(unreadable, recordOf(unreadable, 0, "cmap") + 8);
        const uint32_t records = be16At(unreadable, cmap + 2);
        CHECK_MSG(records >= 1 && records < 8, "the Arabic fixture's character map has a few records");
        for (uint32_t i = 0; i < records; ++i) put16(unreadable, cmap + 4 + 8 * i, 9);   // a platform nothing reads
    }
    write(dir / "no_encoding.ttf", unreadable);
    const std::string bad = (dir / "no_encoding.ttf").generic_string();
    CHECK_MSG(UIFonts::Define("first", {bad, kJapanese}) && UIFonts::Define("merged", {kArabic, bad}) && UIFonts::Define("only", {bad}), "three faces name the file");
    Log::Clear();
    {
        HeadlessImGui imgui;
        ImGuiIO& io = ImGui::GetIO();
        const bool asserting = io.ConfigErrorRecoveryEnableAssert;
        const bool logging = io.ConfigErrorRecoveryEnableDebugLog;
        CHECK_MSG(asserting && logging, "a fresh context asserts on a recoverable error and logs it, which is the setting the flush must put back");
        UIFonts::FlushPending();
        CHECK_MSG(io.ConfigErrorRecoveryEnableAssert == asserting && io.ConfigErrorRecoveryEnableDebugLog == logging, "the context's own settings about asserting and logging are put back as they were");
        CHECK_MSG(std::string(ImGui::GetCurrentContext()->DebugLogBuf.c_str()).find("imgui-error") == std::string::npos,
                  "and ImGui did not say it a second time in its own debug log: this log has said it, with the file's name");
        ImFont* first = UIFonts::Resolve("first");
        CHECK_MSG(first != nullptr && first->IsGlyphInFont(0x3042), "a face whose first file ImGui will not open is built from the next");
        ImFont* merged = UIFonts::Resolve("merged");
        CHECK_MSG(merged != nullptr && merged->IsGlyphInFont(0xFE8D), "and one whose LATER file it will not open keeps the files before it");
        CHECK_MSG(UIFonts::Resolve("only") == nullptr, "and a face with nothing else is no face");
        CHECK_MSG(errorsAbout("no_encoding.ttf", "is not a font ImGui can read") == 1 && errorsAbout("no_encoding.ttf", "is not a font file") == 0,
                  "it is said once, by name, as ImGui's refusal and not as a file that is not a font");
    }
    UIFonts::Reset();
    fs::remove_all(scratch());
}

// Asking for a face that is already so costs nothing. A game that defines its faces at every level load, or a table loaded twice, used to put one more copy of every font
// file into the atlas each time (the atlas never gives one back).
static void testDefiningAFaceAgainWithTheSameFilesIsNoWork() {
    UIFonts::Reset();
    HeadlessImGui imgui;
    CHECK_MSG(UIFonts::Define("body", {kArabic, kJapanese}), "a face is defined");
    UIFonts::FlushPending();
    ImFont* built = UIFonts::Resolve("body");
    CHECK_MSG(built != nullptr, "and built");
    const int fonts = ImGui::GetIO().Fonts->Fonts.Size;
    const int sources = ImGui::GetIO().Fonts->Sources.Size;
    const uint32_t generation = UIFonts::Generation();
    for (int again = 0; again < 5; ++again) {
        CHECK_MSG(UIFonts::Define("body", {kArabic, kJapanese}), "defined again with the same files: accepted");
        UIFonts::FlushPending();
    }
    CHECK_MSG(UIFonts::Generation() == generation, "and nothing changed: the generation a memo of measured text compares did not move");
    CHECK_MSG(UIFonts::Resolve("body") == built, "the face is the font it was");
    CHECK_MSG(ImGui::GetIO().Fonts->Fonts.Size == fonts && ImGui::GetIO().Fonts->Sources.Size == sources,
              "and the atlas did not take another copy of either file (" + std::to_string(ImGui::GetIO().Fonts->Sources.Size) + " sources, was " + std::to_string(sources) + ")");

    // The same names in another order, or one more file, are another face.
    CHECK_MSG(UIFonts::Define("body", {kJapanese, kArabic}), "the same files in another order");
    CHECK_MSG(UIFonts::Resolve("body") == nullptr && UIFonts::Generation() != generation, "are a new face, queued to be built");
    UIFonts::FlushPending();
    CHECK_MSG(UIFonts::Resolve("body") != built, "and the next flush builds it");

    // A face that is queued and not yet built is not queued twice.
    UIFonts::Reset();
    CHECK_MSG(UIFonts::Define("queued", {kArabic}), "a face is queued");
    const uint32_t queuedAt = UIFonts::Generation();
    CHECK_MSG(UIFonts::Define("queued", {kArabic}) && UIFonts::Generation() == queuedAt, "and asked for again before any flush: nothing changes");
    UIFonts::FlushPending();
    CHECK_MSG(UIFonts::Resolve("queued") != nullptr, "it is built once");
    UIFonts::Reset();
}

// A face none of whose files could be used is attempted again when it is defined again with the same files: a font that was not there when the face was first built (a
// file still being copied, a download that finished) is picked up without the game having to rename the face. A face that WAS built is not rebuilt by it.
static void testAFaceThatCouldNotBeBuiltIsTriedAgainWhenItIsDefinedAgain() {
    UIFonts::Reset();
    fs::remove_all(scratch());
    const fs::path file = scratch() / "late" / "late.ttf";
    HeadlessImGui imgui;
    CHECK_MSG(UIFonts::Define("late", {file.generic_string()}), "a face whose file is not there yet is defined");
    UIFonts::FlushPending();
    CHECK_MSG(UIFonts::Resolve("late") == nullptr, "it is not built");
    UIFonts::FlushPending();
    CHECK_MSG(UIFonts::Resolve("late") == nullptr, "and a flush is not an attempt again: the file is read when the face is queued");
    write(file, readAll(kJapanese));
    CHECK_MSG(UIFonts::Define("late", {file.generic_string()}), "the file arrives, and the face is defined again with the same name and file");
    UIFonts::FlushPending();
    ImFont* late = UIFonts::Resolve("late");
    CHECK_MSG(late != nullptr && late->IsGlyphInFont(0x3042), "this time it is built");
    UIFonts::Reset();
    fs::remove_all(scratch());
}

// --- what draws and measures in them -----------------------------------------------------------------------------------------------------------------

// A label that names a face is drawn in it: its glyphs are those the face draws, at the size the face gives, and not what the default font draws for the same bytes.
// The same string is drawn by hand through ImDrawList::AddText in the face (kProbe) and compared with what the system drew (kUi): equal ink, and not the ink of a
// label that names no face.
static void testALabelNamingAFaceIsDrawnInIt() {
    defineTheFixtureFaces();
    HeadlessImGui imgui;
    UIFonts::FlushPending();
    ImFont* japanese = UIFonts::Resolve("japanese");
    ImFont* arabic = UIFonts::Resolve("arabic");
    ImFont* body = UIFonts::Resolve("body");
    CHECK_MSG(japanese != nullptr && arabic != nullptr && body != nullptr, "faces built");
    if (japanese == nullptr || arabic == nullptr || body == nullptr) return;
    const char* kana = "\xE3\x81\x82\xE3\x81\x84\xE3\x81\x86";   // あいう
    const float size = 48.0f;   // authored at 1080 high: one unit is one pixel

    const auto labelAt = [&](const std::string& font) {
        entt::registry registry;
        const auto label = registry.create();
        auto& text = registry.emplace<UITextComponent>(label);
        text.text = kana;
        text.font = font;
        text.fontSize = size;
        text.color = toVec4(kUi);
        text.anchor = UIAnchor::TopLeft;
        text.offset = glm::vec2(100.0f, 100.0f);
        return registry;
    };
    const auto probeIn = [&](ImFont* face) {
        return [face, kana, size](ImDrawList* list) { list->AddText(face, size, ImVec2(100.0f, 100.0f), kProbe, kana); };
    };

    entt::registry named = labelAt("japanese");
    frame(named, probeIn(japanese));
    const Extent drawn = extentOf(kUi);
    const Extent byHand = extentOf(kProbe);
    CHECK_MSG(drawn.vertices > 0 && drawn.vertices == byHand.vertices, "the label draws one quad a glyph, as the face does");
    CHECK_MSG(drawn.width() == byHand.width() && drawn.height() == byHand.height() && drawn.minX == byHand.minX && drawn.minY == byHand.minY,
              "and in the same place and the same size: it is the face's own glyphs");
    const Extent shadow = extentOf(IM_COL32(0, 0, 0, 160));   // the drop shadow's colour: black at 160 of 255 under an opaque label
    CHECK_MSG(shadow.vertices == drawn.vertices && shadow.width() == drawn.width() && shadow.height() == drawn.height(),
              "the label's drop shadow is drawn in the same face, glyph for glyph (" + std::to_string(shadow.vertices) + " vertices, " + std::to_string(shadow.width()) + " wide)");

    entt::registry plain = labelAt("");
    frame(plain);
    const Extent fallback = extentOf(kUi);
    CHECK_MSG(fallback.vertices > 0 && (fallback.width() != drawn.width() || fallback.height() != drawn.height()), "the same bytes in a label that names no face are not drawn the same");

    entt::registry unknown = labelAt("not_in_the_table");
    frame(unknown);
    const Extent unknownExtent = extentOf(kUi);
    CHECK_MSG(unknownExtent.width() == fallback.width() && unknownExtent.height() == fallback.height() && unknownExtent.minX == fallback.minX,
              "a name the table does not define is the default font, exactly: a scene authored against a table does not break without it");

    // The merged face draws kana from the Japanese file: the same as the Japanese face alone.
    entt::registry merged = labelAt("body");
    frame(merged);
    const Extent viaBody = extentOf(kUi);
    CHECK_MSG(viaBody.width() == drawn.width() && viaBody.height() == drawn.height(), "and a two-file face draws it from the file that has it");
    UIFonts::Reset();
}

static void testAButtonCaptionAndAFieldNamingAFaceAreMeasuredAndDrawnInIt() {
    defineTheFixtureFaces();
    HeadlessImGui imgui;
    UIFonts::FlushPending();
    ImFont* japanese = UIFonts::Resolve("japanese");
    CHECK_MSG(japanese != nullptr, "face built");
    if (japanese == nullptr) return;
    const char* kana = "\xE3\x81\x82\xE3\x81\x84";
    const float size = 36.0f;

    // A button's caption is centred on the button, so where it lands depends on the measure: the face's own.
    const auto buttonWith = [&](const std::string& font) {
        entt::registry registry;
        const auto entity = registry.create();
        auto& button = registry.emplace<UIButtonComponent>(entity);
        button.label = kana;
        button.font = font;
        button.fontSize = size;
        button.textColor = toVec4(kUi);
        button.anchor = UIAnchor::TopLeft;
        button.offset = glm::vec2(200.0f, 200.0f);
        button.size = glm::vec2(400.0f, 100.0f);
        return registry;
    };
    entt::registry named = buttonWith("japanese");
    const ImVec2 measured = japanese->CalcTextSizeA(size, 10000.0f, 0.0f, kana);
    frame(named, [&](ImDrawList* list) {
        list->AddText(japanese, size, ImVec2(200.0f + 200.0f - measured.x * 0.5f, 200.0f + 50.0f - measured.y * 0.5f), kProbe, kana);
    });
    const Extent caption = extentOf(kUi);
    const Extent byHand = extentOf(kProbe);
    CHECK_MSG(caption.vertices > 0 && caption.vertices == byHand.vertices && caption.minX == byHand.minX && caption.minY == byHand.minY && caption.maxX == byHand.maxX,
              "a caption in a named face is centred by that face's measure and drawn with its glyphs");
    entt::registry plain = buttonWith("");
    frame(plain);
    const Extent fallback = extentOf(kUi);
    CHECK_MSG(fallback.vertices > 0 && (fallback.minX != caption.minX || fallback.maxX != caption.maxX), "and not where the default font would have put it");

    // A text field: the text is measured and drawn in the face, and so is the placeholder.
    const auto fieldWith = [&](const std::string& font, const std::string& text, const std::string& placeholder) {
        entt::registry registry;
        const auto entity = registry.create();
        auto& field = registry.emplace<UITextFieldComponent>(entity);
        field.text = text;
        field.placeholder = placeholder;
        field.font = font;
        field.fontSize = size;
        field.textColor = toVec4(kUi);
        field.placeholderColor = toVec4(kUi);
        field.anchor = UIAnchor::TopLeft;
        field.offset = glm::vec2(200.0f, 200.0f);
        field.size = glm::vec2(500.0f, 80.0f);
        return registry;
    };
    for (const bool typed : {true, false}) {
        entt::registry named2 = fieldWith("japanese", typed ? kana : "", typed ? "" : kana);
        const ImVec2 inField = japanese->CalcTextSizeA(size, 10000.0f, 0.0f, kana);
        frame(named2, [&](ImDrawList* list) { list->AddText(japanese, size, ImVec2(200.0f + 10.0f, 200.0f + 40.0f - inField.y * 0.5f), kProbe, kana); });
        const Extent shown = extentOf(kUi);
        const Extent expected = extentOf(kProbe);
        CHECK_MSG(shown.vertices > 0 && shown.vertices == expected.vertices && shown.minX == expected.minX && shown.minY == expected.minY && shown.maxX == expected.maxX,
                  std::string(typed ? "typed text" : "the placeholder") + " in a field that names a face is drawn in it, placed by its measure");
    }

    // The caret of a focused field is placed by asking the field's own face how wide the text before it is. Two frames, the caret before the text and after the
    // two kana: the vertices that are only in the second are the caret's, and the face's measure of the text before it says where they must be.
    const auto uiVertices = [] {
        std::set<std::pair<float, float>> positions;
        const ImDrawData* data = ImGui::GetDrawData();
        for (int list = 0; data != nullptr && list < data->CmdListsCount; ++list) {
            for (const ImDrawVert& vertex : data->CmdLists[list]->VtxBuffer) {
                if (vertex.col == kUi) positions.insert({vertex.pos.x, vertex.pos.y});
            }
        }
        return positions;
    };
    const auto withCaret = [&](int caret) {
        entt::registry registry = fieldWith("japanese", kana, "");
        auto& field = registry.get<UITextFieldComponent>(registry.view<UITextFieldComponent>().front());
        field.focused = true;
        field.caret = caret;
        frame(registry);
        return uiVertices();
    };
    const std::set<std::pair<float, float>> atStart = withCaret(0);
    const std::set<std::pair<float, float>> afterTwo = withCaret(6);
    float low = 1e9f, high = -1e9f;
    int caretVertices = 0;
    for (const auto& vertex : afterTwo) {
        if (atStart.count(vertex) != 0) continue;
        low = std::min(low, vertex.first);
        high = std::max(high, vertex.first);
        ++caretVertices;
    }
    const float caretX = 200.0f + 10.0f + japanese->CalcTextSizeA(size, 10000.0f, 0.0f, kana).x;
    CHECK_MSG(caretVertices >= 4 && std::fabs((low + high) * 0.5f - caretX) <= 1.0f,
              "the caret of a focused field is where the field's face puts the end of the text before it (at " + std::to_string((low + high) * 0.5f) + ", expected " + std::to_string(caretX) + ")");
    UIFonts::Reset();
}

// A stack row is as tall as the label's own face makes it. The stack measures the label before the draw pass places it, and the two must agree about the face or the
// label overflows the box the stack reserved (UISystem.cpp says the same of the wrap).
static void testAStackMeasuresALabelInItsOwnFace() {
    defineTheFixtureFaces();
    HeadlessImGui imgui;
    UIFonts::FlushPending();
    ImFont* arabic = UIFonts::Resolve("arabic");
    CHECK_MSG(arabic != nullptr, "face built");
    if (arabic == nullptr) return;
    const float size = 40.0f;
    const std::string line = "Hello \xEF\xBA\x8D";

    const auto stackWith = [&](const std::string& font, entt::entity& child) {
        entt::registry registry;
        const auto stack = registry.create();
        registry.emplace<UIStackComponent>(stack);
        child = registry.create();
        auto& text = registry.emplace<UITextComponent>(child);
        text.text = line;
        text.font = font;
        text.fontSize = size;
        registry.emplace<HierarchyComponent>(child).parent = stack;
        return registry;
    };
    const auto rowOf = [&](const std::string& font) {
        entt::entity child = entt::null;
        entt::registry registry = stackWith(font, child);
        ImGui::NewFrame();
        const UIRect rect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)};
        const UICanvas::StackedLayout layout = UISystem::LayoutStacks(registry, rect, ImGui::GetFont(), UICanvas::ScaleOf(registry, rect));
        ImGui::EndFrame();
        const auto found = layout.rects.find(child);
        return found == layout.rects.end() ? glm::vec2(-1.0f) : found->second.size();
    };
    const ImVec2 inArabic = arabic->CalcTextSizeA(size, 10000.0f, 0.0f, line.c_str());
    const glm::vec2 named = rowOf("arabic");
    CHECK_MSG(named.x == inArabic.x && named.y == inArabic.y, "the row of a label that names a face is that face's measure of it (" + std::to_string(named.x) + " x " + std::to_string(named.y) +
                                                                   ", expected " + std::to_string(inArabic.x) + " x " + std::to_string(inArabic.y) + ")");
    const glm::vec2 plain = rowOf("");
    CHECK_MSG(plain.x != named.x, "and not the default font's, which has not that face's widths");
    CHECK_MSG(rowOf("not_in_the_table") == plain, "an undefined name measures as the default font does");
    UIFonts::Reset();
}

// --- HK15: UISystem::MeasureText -----------------------------------------------------------------------------------------------------------------------------
//
// The pixels a string will take, from the same face lookup and the same ImGui call the drawing code uses, so a game sizes a panel or places a caret by it instead
// of by a count of letters. It refuses, with an empty answer and one log line, where a number would be a guess: no ImGui to measure with, a face that is not built,
// and inside a tick (a font belongs to the window, so a simulation that measured one would not replay).

static int measureRefusals(const std::string& what) {
    int count = 0;
    for (const Log::Entry& entry : Log::Snapshot()) {
        if (entry.category == "UISystem" && entry.message.find("MeasureText") != std::string::npos && entry.message.find(what) != std::string::npos) ++count;
    }
    return count;
}

static void testMeasureTextIsWhatTheDrawingCodeMeasures() {
    defineTheFixtureFaces();
    HeadlessImGui imgui;
    UIFonts::FlushPending();
    CHECK_MSG(UIFonts::Resolve("body") != nullptr && UIFonts::Resolve("arabic") != nullptr, "faces built");
    entt::registry registry;
    ImGui::NewFrame();

    // Against the layout pass, which measures a label in a stack with the drawing code's own call, at a screen twice the reference height (scale 2).
    const UIRect screen{glm::vec2(0.0f), glm::vec2(3840.0f, 2160.0f)};
    const float scale = UICanvas::ScaleOf(registry, screen);
    CHECK_NEAR(scale, 2.0f);
    for (const bool wrapped : {false, true}) {
        entt::registry hud;
        const auto stack = hud.create();
        hud.emplace<UIStackComponent>(stack);
        const auto child = hud.create();
        auto& text = hud.emplace<UITextComponent>(child);
        text.text = "A long enough line of words that wraps at least once when asked, \xE3\x81\x82\xE3\x81\x84";
        text.font = "body";
        text.fontSize = 32.0f;
        text.wrapWidth = wrapped ? 200.0f : 0.0f;
        hud.emplace<HierarchyComponent>(child).parent = stack;
        const UICanvas::StackedLayout layout = UISystem::LayoutStacks(hud, screen, ImGui::GetFont(), scale);
        const auto found = layout.rects.find(child);
        CHECK_MSG(found != layout.rects.end(), "the premise: the label has a row");
        if (found == layout.rects.end()) continue;
        const auto measured = UISystem::MeasureText(registry, text.text, "body", 64.0f, wrapped ? 400.0f : 0.0f);
        CHECK_MSG(measured.has_value(), "a built face is measured");
        if (!measured) continue;
        CHECK_NEAR(found->second.size().x, measured->x);
        CHECK_NEAR(found->second.size().y, measured->y);
        if (wrapped) CHECK_MSG(measured->y > 64.0f * 1.5f && measured->x <= 400.0f + 1.0f, "the premise: it wrapped, inside the wrap width");
    }

    // Against the draw data: a button's caption is centred on the button by its measure, so the first glyph sits where MeasureText says it does.
    entt::registry hud;
    const auto entity = hud.create();
    auto& button = hud.emplace<UIButtonComponent>(entity);
    button.label = "Wide label";
    button.font = "arabic";
    button.fontSize = 48.0f;
    button.anchor = UIAnchor::TopLeft;
    button.offset = glm::vec2(100.0f, 100.0f);
    button.size = glm::vec2(800.0f, 120.0f);
    button.textColor = glm::vec4(0.0f, 1.0f, 0.0f, 1.0f);
    ImGui::EndFrame();
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
    ImGui::SetNextWindowSize(ImVec2(1920.0f, 1080.0f));
    ImGui::Begin("game", nullptr, ImGuiWindowFlags_NoDecoration);
    UICanvas::UIPointer pointer;
    pointer.position = glm::vec2(-4000.0f);
    UISystem::Render(hud, UIRect{glm::vec2(0.0f), glm::vec2(1920.0f, 1080.0f)}, pointer, UICanvas::UIKeyboard{}, glm::mat4(1.0f));
    float leftmost = 1e9f;
    const ImDrawList* list = ImGui::GetWindowDrawList();
    for (const ImDrawVert& vertex : list->VtxBuffer) {
        if (vertex.col == IM_COL32(0, 255, 0, 255)) leftmost = std::min(leftmost, vertex.pos.x);
    }
    ImGui::End();
    const auto caption = UISystem::MeasureText(registry, button.label, "arabic", 48.0f);
    ImFont* face = UIFonts::Resolve("arabic");
    CHECK(caption.has_value() && face != nullptr);
    if (caption && face != nullptr) {
        const ImFontGlyph* first = face->GetFontBaked(48.0f)->FindGlyph('W');
        const float origin = std::trunc(500.0f - caption->x * 0.5f);   // the button's centre is 500; ImGui truncates a text origin to a whole pixel
        CHECK_MSG(std::fabs(leftmost - (origin + first->X0)) < 0.01f,
                  "the drawn caption starts where its measure puts it (" + std::to_string(leftmost) + " against " + std::to_string(origin + first->X0) + ")");
    }
    ImGui::EndFrame();
    UIFonts::Reset();
}

static void testMeasureTextSeesTheScriptsItsFaceHolds() {
    defineTheFixtureFaces();
    HeadlessImGui imgui;
    UIFonts::FlushPending();
    entt::registry registry;
    ImGui::NewFrame();
    const std::string japanese = "\xE3\x81\x93\xE3\x82\x93\xE3\x81\xAB\xE3\x81\xA1\xE3\x81\xAF";   // five kana
    const auto merged = UISystem::MeasureText(registry, japanese, "body", 40.0f);
    const auto latinOnly = UISystem::MeasureText(registry, japanese, "arabic", 40.0f);
    CHECK(merged.has_value() && latinOnly.has_value());
    if (merged && latinOnly) {
        // A face without the glyphs draws a replacement glyph in their place, which is narrower than the kana here: the merged face measures the Japanese face's own widths.
        const auto japaneseOnly = UISystem::MeasureText(registry, japanese, "japanese", 40.0f);
        CHECK_MSG(japaneseOnly && merged->x == japaneseOnly->x && merged->x > latinOnly->x,
                  "five kana are wider in the face that holds them than in the Latin-only one (" + std::to_string(merged->x) + " against " + std::to_string(latinOnly->x) + ")");
    }
    // Not a count of bytes or of letters: an e with an acute accent (two bytes) is one glyph as wide as an e in the default face, and an i is narrower than a W in a
    // proportional one.
    const auto accented = UISystem::MeasureText(registry, "\xC3\xA9", "", 26.0f);
    const auto plain = UISystem::MeasureText(registry, "e", "", 26.0f);
    CHECK_MSG(accented && plain && accented->x == plain->x, "one glyph each in the default font");
    const auto narrow = UISystem::MeasureText(registry, "iiii", "arabic", 40.0f);
    const auto wide = UISystem::MeasureText(registry, "WWWW", "arabic", 40.0f);
    CHECK_MSG(narrow && wide && wide->x > narrow->x * 2.0f, "glyph widths, not a count");
    // The empty name, and a name the table never defined, are the default font, as the drawing code draws them.
    const ImVec2 byDefault = ImGui::GetFont()->CalcTextSizeA(30.0f, FLT_MAX, 0.0f, "Menu");
    const auto empty = UISystem::MeasureText(registry, "Menu", "", 30.0f);
    const auto unknown = UISystem::MeasureText(registry, "Menu", "not_in_the_table", 30.0f);
    CHECK_MSG(empty && empty->x == byDefault.x && empty->y == byDefault.y, "the default font");
    CHECK_MSG(unknown && unknown->x == byDefault.x && unknown->y == byDefault.y, "and an unknown name draws, and measures, in it");
    ImGui::EndFrame();
    UIFonts::Reset();
}

static void testMeasureTextRefusesWhereANumberWouldBeAGuess() {
    UIFonts::Reset();
    entt::registry registry;
    Log::Clear();
    CHECK_MSG(!UISystem::MeasureText(registry, "Menu", "", 30.0f).has_value(), "with no ImGui context there is nothing to measure with");
    CHECK_MSG(!UISystem::MeasureText(registry, "Menu", "", 30.0f).has_value(), "again");
    CHECK_MSG(measureRefusals("ImGui") == 1, "and it says so once (" + std::to_string(measureRefusals("ImGui")) + ")");

    HeadlessImGui imgui;
    CHECK_MSG(!UISystem::MeasureText(registry, "Menu", "", 30.0f).has_value(), "nor before the first frame, when there is no font yet");

    ImGui::NewFrame();
    CHECK_MSG(UISystem::MeasureText(registry, "Menu", "", 30.0f).has_value(), "the control: in a frame it measures");
    CHECK_MSG(!UISystem::MeasureText(registry, "Menu", "", 0.5f).has_value(), "below one pixel nothing is drawn, so there is no size to give");
    CHECK_MSG(!UISystem::MeasureText(registry, "Menu", "", std::nanf("")).has_value(), "nor for a size that is not a number");

    Log::Clear();
    CHECK(UIFonts::Define("later", {kJapanese}));
    CHECK_MSG(!UISystem::MeasureText(registry, "Menu", "later", 30.0f).has_value(), "a face that is defined and not built yet is not measured by the default font");
    CHECK_MSG(!UISystem::MeasureText(registry, "Menu", "later", 30.0f).has_value(), "twice");
    CHECK_MSG(measureRefusals("later") == 1, "named once");
    ImGui::EndFrame();
    UIFonts::FlushPending();
    ImGui::NewFrame();
    CHECK_MSG(UISystem::MeasureText(registry, "Menu", "later", 30.0f).has_value(), "and measured once it is built");

    Log::Clear();
    EventQueue::BeginTick(registry);
    CHECK_MSG(!UISystem::MeasureText(registry, "Menu", "", 30.0f).has_value(), "inside a tick it refuses");
    CHECK_MSG(!UISystem::MeasureText(registry, "Menu", "", 30.0f).has_value(), "twice");
    EventQueue::EndTick(registry);
    CHECK_MSG(measureRefusals("tick") == 1, "saying why, once");
    CHECK_MSG(UISystem::MeasureText(registry, "Menu", "", 30.0f).has_value(), "and measures again after the tick");
    ImGui::EndFrame();
    UIFonts::Reset();
}

static void runTests() {
    testDefineRefusesWhatCannotBeAFaceAndRemembersWhatCan();
    testTheFixtureTableLoadsRelativeToItsOwnFolder();
    testATableThatIsWrongIsRefusedWithItsReasonAndKeepsWhatWasGood();
    testFlushBuildsTheFacesAndLeavesTheDefaultFontFirst();
    testFontFallbackServesEachScriptFromItsFace();
    testAFaceDefinedAgainAfterItWasBuiltIsBuiltAgain();
    testTwoLiveContextsEachGetTheFacesAndOnlyADestroyedOneForgetsThem();
    testTheShutdownHookIsAddedOnceAndNotAtEveryFlush();
    testAFileThatIsNotAFontIsNeverHandedToImGui();
    testAFaceIsRebuiltIntoANewContextAndANewContextStartsWithNone();
    testAFileThatCannotBeUsedIsSaidOnceAndTheFaceIsBuiltFromTheRest();
    testEveryKindOfFontFileIsLetThroughAndOnlyThose();
    testAFontFileThatIsCutShortOrDamagedIsRefusedByNameAndNeverReachesImGui();
    testAFileImGuiWillNotOpenIsRefusedWithALineAndNotAnAssertion();
    testDefiningAFaceAgainWithTheSameFilesIsNoWork();
    testAFaceThatCouldNotBeBuiltIsTriedAgainWhenItIsDefinedAgain();
    testALabelNamingAFaceIsDrawnInIt();
    testAButtonCaptionAndAFieldNamingAFaceAreMeasuredAndDrawnInIt();
    testAStackMeasuresALabelInItsOwnFace();

    // HK15: MeasureText.
    testMeasureTextIsWhatTheDrawingCodeMeasures();
    testMeasureTextSeesTheScriptsItsFaceHolds();
    testMeasureTextRefusesWhereANumberWouldBeAGuess();
}

// The floor is the count (GCC 13.3 and Clang 18.1.3 agree, Linux x64): a floor far under what a suite makes lets a block of cases fall out of runTests() and stay green. Raised in step with the cases, never lowered.
TEST_MAIN("test_uitext", 445)
