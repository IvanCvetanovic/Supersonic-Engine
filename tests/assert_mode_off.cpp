// test_assert's translation unit that compiles core/Assert.hpp with asserts DISABLED, whatever this tree was configured with.
#undef SUPERSONIC_ENABLE_ASSERTS
#define SUPERSONIC_ENABLE_ASSERTS 0
#include "core/Assert.hpp"

#include "assert_modes.hpp"

namespace assert_modes {

void offAssert(int& evaluations, bool condition) {
    SUPERSONIC_ASSERT((++evaluations, condition));
}

int offVerify(int& evaluations, int value) {
    return SUPERSONIC_VERIFY((++evaluations, value));
}

} // namespace assert_modes
