#pragma once

#include <glm/glm.hpp>

#include <cstdint>
#include <cstring>

namespace Supersonic {

// What the transform pass remembers about one entity between two calls (card S17, step 2), so that an entity whose inputs have not
// changed is not recomputed. Runtime only: in no scene, no snapshot, no hash and no recording, created by TransformSystem itself
// beside WorldTransformComponent for every entity with a TransformComponent.
//
// THE RULE, and the whole of the proof that it changes no bit: the pass computes one matrix per entity as a PURE function of
// bits, namely
//
//     a root       matrix = getModelMatrix(local)                       (local = position, rotation, scale: nine floats)
//     the rest     matrix = left * getModelMatrix(local)                (left = the parent's finished matrix, or the identity
//                                                                        when no ancestor was composed in this call)
//
// and getModelMatrix and the 4x4 product are deterministic functions of their operands' bits (DetMath, no libm, no state). So the
// pass stores the inputs it computed from and what it got, and a later call whose inputs are EQUAL BYTE FOR BYTE (memcmp: a -0.0 is
// not a 0.0 and a NaN is the NaN it was, which is the strength a bit-identical claim needs) takes the stored result. The two kinds
// are kept apart because `I * M` is not always `M` (a -0.0 entry of M comes out +0.0 through the product), so a root that becomes
// a child of nothing must not be answered with the root's old result, and the other way round.
//
// WorldTransformComponent::matrix is NOT the cache. Whatever a game or a system wrote there between two passes (a socket, a
// parallax layer: both do) is overwritten by the pass, hit or miss, exactly as before; the stored result lives here.
struct TransformMemoComponent {
    enum class Kind : uint8_t { Empty = 0, Root = 1, Composed = 2 };

    Kind kind{Kind::Empty};
    float local[9]{};    // position, rotation, scale
    glm::mat4 left{1.0f};   // the left operand of a Composed step; unused by a Root
    glm::mat4 result{1.0f};

    bool holds(Kind wanted, const float (&now)[9], const glm::mat4* leftNow) const {
        if (kind != wanted) return false;
        if (std::memcmp(local, now, sizeof(local)) != 0) return false;
        return leftNow == nullptr || std::memcmp(&left, leftNow, sizeof(glm::mat4)) == 0;
    }

    void store(Kind computed, const float (&now)[9], const glm::mat4* leftNow, const glm::mat4& produced) {
        kind = computed;
        std::memcpy(local, now, sizeof(local));
        if (leftNow) left = *leftNow;
        result = produced;
    }
};

// How often the memo answered, for a test or a bench that wants to know it did. A registry-context object the pass fills only when
// somebody put one there (as SimCounts is), so nothing prints it and the speed gate's rows do not move. A flow: it adds to what is
// there, and the one who made it resets it.
struct TransformPassStats {
    uint64_t memoHits{0};     // matrices taken from the memo (they still count as resolved in SimCounts)
    uint64_t memoMisses{0};   // matrices computed: one getModelMatrix call each
};

} // namespace Supersonic
