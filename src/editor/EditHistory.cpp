#include "editor/EditHistory.hpp"

#include "core/EntityIds.hpp"
#include "core/SceneSerializer.hpp"

namespace Supersonic {

namespace {

// The snapshot text with the header's NextEntityId line taken out, for comparing and for
// nothing else. The counter has to be IN the snapshot - undo and Stop put it back with the
// scene - but a change that moves only the counter (an entity created and destroyed between
// two checks, which the editor's 8-frame window makes easy) is not an edit anyone can see, and
// recording it would be a step whose undo does nothing and a redo stack emptied for no reason.
//
// The line is found by its two-space indent, which only the header's key has: entities and
// components are written deeper, and a string cannot hold a raw newline.
std::string withoutCounterLine(const std::string& text) {
    static const std::string kKey = "\n  \"NextEntityId\": ";
    const size_t at = text.find(kKey);
    if (at == std::string::npos) return text;
    const size_t end = text.find('\n', at + 1);
    std::string kept = text;
    kept.erase(at + 1, end == std::string::npos ? std::string::npos : end - at);
    return kept;
}

// Whether two snapshots are the same scene: equal text, or equal but for the counter. Equal text
// is the common answer and is checked first, so the copy below is paid only when something differs.
bool sameScene(const std::string& a, const std::string& b) {
    return a == b || withoutCounterLine(a) == withoutCounterLine(b);
}

} // namespace

EditHistory::Snapshot EditHistory::capture(entt::registry& registry) {
    // THE SAFETY NET for stable ids (core/EntityIds.hpp), so the next editor feature that
    // creates an entity with a bare create() cannot recreate the gap. In an in-use registry
    // the scene loader gives every id-less entity an id, so an entity nobody numbered is
    // numbered only when a snapshot is LOADED - and then the live text changes against the
    // history's present text, CommitIfChanged records a step nobody made, and the redo stack
    // it empties was a real one. Every Reset, CommitIfChanged, Undo and Redo comes through
    // here, so numbering first makes a snapshot of an in-use registry the text the loader
    // would write back. It mutates the registry, which is fine: the first capture after an
    // id-less entity appears is already a real change (the entity), and in a registry that
    // is not in use, or whose entities all have ids, this does nothing.
    EntityIds::AssignAll(registry);

    Snapshot snapshot;
    // Full precision, so an undo restores what was there and a change smaller than
    // the sixth digit is a change the history can see.
    snapshot.text = SceneSerializer::SerializeSnapshot(registry);
    // Counted by walking the entity view rather than asking the registry for a
    // size: registry.size() includes destroyed handles still in the free list,
    // and storage<entt::entity>().in_use() is deprecated in this EnTT.
    size_t live = 0;
    for ([[maybe_unused]] auto entity : registry.view<entt::entity>()) ++live;
    snapshot.entityCount = live;
    return snapshot;
}

bool EditHistory::restore(entt::registry& registry, const Snapshot& snapshot) {
    return SceneSerializer::DeserializeFromString(registry, snapshot.text).ok;
}

void EditHistory::Reset(entt::registry& registry) {
    m_current = capture(registry);
    m_undo.clear();
    m_redo.clear();
    m_initialised = true;
}

bool EditHistory::CommitIfChanged(entt::registry& registry) {
    if (!m_initialised) {
        Reset(registry);
        return false;
    }

    Snapshot latest = capture(registry);
    if (latest.text == m_current.text) return false;
    if (sameScene(latest.text, m_current.text)) {
        // Only the counter moved. No step, no redo emptied; but the present takes the new
        // counter, so the next real step records it and an undo of that step does not put the
        // counter behind an id that was handed out and destroyed in between.
        m_current = std::move(latest);
        return false;
    }

    m_undo.push_back(std::move(m_current));
    if (m_undo.size() > kMaxDepth) m_undo.pop_front();

    m_current = std::move(latest);

    // A new edit invalidates the redo branch, which is what every editor does
    // and what stops redo from replaying a scene that no longer exists.
    m_redo.clear();
    return true;
}

bool EditHistory::Undo(entt::registry& registry) {
    if (m_undo.empty()) return false;

    Snapshot target = std::move(m_undo.back());
    m_undo.pop_back();

    // A restore that fails - a snapshot a component's reader refuses, which a
    // game's own codec can produce - used to pop the step and return false,
    // so the step was gone and the scene unchanged: the one combination that
    // cannot be retried. The step goes back where it was.
    if (!restore(registry, target)) {
        m_undo.push_back(std::move(target));
        return false;
    }

    m_redo.push_back(std::move(m_current));
    if (m_redo.size() > kMaxDepth) m_redo.pop_front();

    // Re-captured rather than assumed equal to `target`. Assuming a restore
    // reproduces byte-identical text made the next CommitIfChanged see a
    // spurious difference, record a phantom step and clear the redo stack - so
    // redo never worked and undo could not go back more than one step.
    m_current = capture(registry);
    return true;
}

bool EditHistory::Redo(entt::registry& registry) {
    if (m_redo.empty()) return false;

    Snapshot target = std::move(m_redo.back());
    m_redo.pop_back();

    if (!restore(registry, target)) {
        m_redo.push_back(std::move(target));
        return false;
    }

    m_undo.push_back(std::move(m_current));
    if (m_undo.size() > kMaxDepth) m_undo.pop_front();

    m_current = capture(registry);
    return true;
}

std::string EditHistory::describe(const Snapshot& from, const Snapshot& to) {
    if (to.entityCount > from.entityCount) return "Undo Create Entity";
    if (to.entityCount < from.entityCount) return "Undo Delete Entity";
    return "Undo Edit";
}

std::string EditHistory::UndoLabel() const {
    if (m_undo.empty()) return "Undo";
    return describe(m_undo.back(), m_current);
}

std::string EditHistory::RedoLabel() const {
    if (m_redo.empty()) return "Redo";
    std::string label = describe(m_current, m_redo.back());
    label.replace(0, 4, "Redo"); // "Undo X" -> "Redo X"
    return label;
}

} // namespace Supersonic
