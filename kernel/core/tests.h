#pragma once

// In-kernel self tests (boot with "test" on the kernel command line).
// Returns the number of failed tests.
int run_kernel_tests();
