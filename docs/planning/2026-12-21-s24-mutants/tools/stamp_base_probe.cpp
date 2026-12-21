#include "NavFixtures.hpp"
#include "core/NavSystem.hpp"
#include <cstdio>
using namespace Supersonic;
int main() {
    entt::registry registry;
    navfix::BuildStampScene(registry);
    NavBounds bounds;
    NavGrid grid;
    grid.Resize(12, 12);
    const uint32_t blocked = NavSystem::StampColliders(registry, bounds, grid);
    std::printf("blocked %u hash %llu\n", blocked, static_cast<unsigned long long>(grid.Hash()));
    return 0;
}
