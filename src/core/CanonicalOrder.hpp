#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

#include <entt/entt.hpp>

#include "core/EntityIds.hpp"
#include "core/PhysicsSettings.hpp"

// The one order a tick walks its pools in when a scene asks for it (card HS18). A view's own order is the pool's history: the order the entities and their
// components were made in, the holes a destroy left (EnTT moves the last element into one) and the order a slot load remade them in. With the scene's
// switches on, the passes whose results depend on it walk ascending by EntityIds::Before instead, so two worlds with the same ids and state compute the
// same ticks. With them off a pass walks the view's own iterators, and nothing is copied or sorted.
//
// A view can be given to a Walk only while the loop it serves makes no entity or component of the types in it, and destroys none of them: an ordered walk
// holds a copy of the list and does not see the change that the view's own walk would.
namespace Supersonic::CanonicalOrder {

// PhysicsSettings::canonicalOrder of this registry: the solver, the queries, the contact Exits and the full sprite list's drop.
inline bool Physics(const entt::registry& registry) {
    const auto* settings = registry.ctx().find<const PhysicsSettings>();
    return settings != nullptr && settings->canonicalOrder;
}

// PhysicsSettings::canonicalScriptOrder of this registry: the order scripts run in.
inline bool Scripts(const entt::registry& registry) {
    const auto* settings = registry.ctx().find<const PhysicsSettings>();
    return settings != nullptr && settings->canonicalScriptOrder;
}

// A view's entities for a range-for: the view's own order, or a copy of it sorted by EntityIds::Before when `canonical`.
template <typename View>
class Walk {
public:
    using ViewIterator = decltype(std::declval<const View&>().begin());

    Walk(const entt::registry& registry, View view, bool canonical) : m_view(std::move(view)), m_canonical(canonical) {
        if (!canonical) return;
        for (const entt::entity entity : m_view) m_sorted.push_back(entity);
        std::sort(m_sorted.begin(), m_sorted.end(), [&registry](entt::entity a, entt::entity b) { return EntityIds::Before(registry, a, b); });
    }

    class Iterator {
    public:
        Iterator(const Walk& walk, ViewIterator at, std::size_t index) : m_walk(&walk), m_at(at), m_index(index) {}
        entt::entity operator*() const { return m_walk->m_canonical ? m_walk->m_sorted[m_index] : *m_at; }
        Iterator& operator++() {
            if (m_walk->m_canonical) ++m_index;
            else ++m_at;
            return *this;
        }
        bool operator!=(const Iterator& other) const { return m_walk->m_canonical ? m_index != other.m_index : m_at != other.m_at; }

    private:
        const Walk* m_walk;
        ViewIterator m_at;
        std::size_t m_index;
    };

    Iterator begin() const { return Iterator{*this, m_view.begin(), 0}; }
    Iterator end() const { return Iterator{*this, m_view.end(), m_sorted.size()}; }

private:
    View m_view;
    bool m_canonical;
    std::vector<entt::entity> m_sorted;
};

template <typename View>
Walk(const entt::registry&, View, bool) -> Walk<View>;

} // namespace Supersonic::CanonicalOrder
