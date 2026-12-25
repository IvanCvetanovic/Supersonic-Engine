#include "core/OrderSystem.hpp"

// Stub: the tests come first.
namespace Supersonic {

namespace {
constexpr std::array<const char*, kOrderKindCount> kKindNames = {"move", "attackMove", "patrol", "stop", "hold"};
} // namespace

const char* OrderKindName(OrderKind kind) {
    const auto index = static_cast<std::size_t>(kind);
    return index < kKindNames.size() ? kKindNames[index] : "move";
}

bool OrderKindFromName(std::string_view name, OrderKind& out) {
    for (std::size_t i = 0; i < kKindNames.size(); ++i) {
        if (name == kKindNames[i]) {
            out = static_cast<OrderKind>(i);
            return true;
        }
    }
    return false;
}
bool OrderHandlers::Register(uint8_t, Handler) { return false; }
const OrderHandlers::Handler* OrderHandlers::Find(uint8_t) const { return nullptr; }

namespace OrderSystem {
OrderReport Update(entt::registry&, std::span<const Command>, const OrderWorld&, const OrderHandlers*) { return {}; }
bool Resume(entt::registry&, entt::entity) { return false; }
bool Clear(entt::registry&, entt::entity) { return false; }
} // namespace OrderSystem
} // namespace Supersonic
