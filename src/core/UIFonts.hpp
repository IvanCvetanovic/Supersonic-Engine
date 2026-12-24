#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

struct ImFont;

namespace Supersonic {

// Named faces for the UI, each with a per-script fallback chain, and the one place that loads the table of them (S13).
//
// A UI label or button or text field may name a face (`font`); the empty name is the ImGui default font exactly as before. A face is a list of font
// files: the FIRST is the face, and every later one is merged under it (ImFontConfig::MergeMode), so ImGui falls back file by file for any code point the
// ones before it do not have. That is the script routing a game used to write by hand (Latin from one file, Japanese from another, Arabic from a third) in
// a handful of lines, with no glyph ranges: the atlas is dynamic, and a glyph is baked the first time it is drawn.
//
// COMPONENTS STORE NAMES, NEVER POINTERS. An ImFont is the atlas's, and the atlas may be rebuilt (a context made again, fonts added, a size baked); `Resolve`
// answers a pointer for THIS frame and the caller does not keep it.
//
// THE FLOW. `Define` and `LoadTable` only QUEUE: nothing reads a font file or touches ImGui. `FlushPending` builds what is queued into the current ImGui
// context, and is called at the top of VulkanRenderer::NewImGuiFrame (before the backend's own NewFrame and before ImGui::NewFrame) and by a suite that has
// an ImGui context and no renderer. A face that was queued while no context existed waits for one. The renderer's old comment warns against adding a font
// after the Vulkan backend exists (a font texture the backend may already have recorded); the backend this engine vendors makes its textures from the atlas
// as they change (ImGuiBackendFlags_RendererHasTextures), which is what makes a mid-run add safe on paper; that it is safe on a real GPU under the
// validation layers is a step of the local handoff, not a cloud claim.
namespace UIFonts {

struct TableResult {
    bool ok{false};
    size_t faces{0};         // how many faces the file defined
    std::string message;     // why not, when it is not ok
};

// Queues (or replaces) the face `name`, whose files are read in order: the first is the face, the rest are merged under it. A path is used as it is
// written (relative to the working directory, as every asset path is) unless a table gave it, in which case LoadTable has already made it so. False for an
// empty name or no file at all.
//
// A name that is already defined with OTHER files (or the same ones in another order) is replaced and rebuilt: the old ImFont stays in the atlas, unreferenced, and the atlas
// never gives its bytes back. A name defined again with the SAME files, while the face is built or waiting to be, is left exactly as it is (true, no work, the generation does
// not move), so a game that defines its faces at every level load does not take another copy of every font file each time. The one exception is how a game asks for another try:
// a face that was attempted and could not be built (no file of it was usable when it was read) is queued again by the same call, so a font that was still being copied the first
// time is picked up without renaming the face. (Nothing polls the files: a face is read when it is queued.)
bool Define(const std::string& name, const std::vector<std::string>& files);

// Reads a table, {"Fonts": {"body": ["fonts/A.ttf", "fonts/B.ttf"]}}, and Defines each face. A relative file path is relative to the TABLE'S OWN FOLDER, so a
// table travels with its fonts wherever the folder is put; an absolute one is kept. The path of the table is remembered (TablePath). A table that is not
// there, is not JSON, has no "Fonts" object, has a face with no name or has a face that is not a non-empty array of strings is refused with the reason, and defines nothing from the
// part it refused (a face before the bad one is kept: the file is read once and each face is its own thing).
TableResult LoadTable(const std::string& path);

// What a font table says, read without defining a face: the same file, checks and messages as LoadTable, and the same face files (joined to the table's
// folder). `hasFonts` false is a file that is not a font table at all; with it true and `ok` false, `faces` holds the ones before the first bad one.
struct Table {
    bool ok{false};
    bool hasFonts{false};
    std::string message;
    std::vector<std::pair<std::string, std::vector<std::string>>> faces;
    // Every file a face names, once each, in the faces' order.
    std::vector<std::string> Files() const;
};
Table ReadTable(const std::string& path);

// Builds every queued face into the current ImGui context. Does nothing without a context. Safe to call every frame (nothing queued: nothing done).
// A file that cannot be used is logged ONCE, by name, and the face is built from the files that can be; a face with none stays unbuilt and `Resolve` answers nothing
// for it, so the caller draws with the default font. A file that cannot be used is one that cannot be read, that is not a font (it does not start like one, is 100 bytes
// or fewer, or is cut short or lists tables that are not all inside it: the sentence says which), or that ImGui's loader will not open; none of them reaches an assertion,
// in a build with asserts on or off. What is NOT checked is the inside of a table: stb_truetype is trusting about a font whose tables are the right size and hold wrong
// numbers, as it is for every user of it.
void FlushPending();

// The font to draw `name` with this frame, or null for an empty name, an unknown one, or a face that is not built (no file readable, or FlushPending has not
// run): the caller then uses ImGui::GetFont().
ImFont* Resolve(const std::string& name);

// Whether `name` has been defined (queued or built).
bool Has(const std::string& name);

// The defined names, sorted: what the Inspector offers.
std::vector<std::string> Names();

// Every font file the defined faces name, in the order they were defined and without repeats, as they would be opened; and those of them that are not on
// disk. A pure file check, no ImGui: the app uses the second to refuse to start a packaged game whose faces are missing, and the packager the first.
std::vector<std::string> Files();
std::vector<std::string> MissingFiles();

// The path of the table most recently loaded, as it was given; empty when none was.
const std::string& TablePath();

// Counts up every time the set of faces changes (a Define, a build): what a memo of measured text compares to know its answers are stale.
uint32_t Generation();

// Forgets every face and the table: for a suite, and for a process that destroys its ImGui context and makes another.
void Reset();

} // namespace UIFonts

} // namespace Supersonic
