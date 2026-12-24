// test_assert's translation unit that compiles core/Assert.hpp with asserts ENABLED, whatever this tree was configured with.
#undef SUPERSONIC_ENABLE_ASSERTS
#define SUPERSONIC_ENABLE_ASSERTS 1
#include "core/Assert.hpp"

#include "assert_modes.hpp"

namespace assert_modes {

void onAssert(int& evaluations, bool condition) {
    SUPERSONIC_ASSERT((++evaluations, condition));
}

int onVerify(int& evaluations, int value) {
    return SUPERSONIC_VERIFY((++evaluations, value));
}

int& onVerifyKeepsAReference(int& lvalue) {
    int& same = SUPERSONIC_VERIFY(lvalue);
    return same;
}

} // namespace assert_modes
