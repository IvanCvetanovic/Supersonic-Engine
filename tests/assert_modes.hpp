// Functions of test_assert's two extra translation units (assert_mode_on.cpp, assert_mode_off.cpp): each uses the macros with its own setting of
// SUPERSONIC_ENABLE_ASSERTS, so both modes are covered in every tree.
#pragma once

namespace assert_modes {

void onAssert(int& evaluations, bool condition);
int onVerify(int& evaluations, int value);
int& onVerifyKeepsAReference(int& lvalue);
void offAssert(int& evaluations, bool condition);
int offVerify(int& evaluations, int value);

} // namespace assert_modes
