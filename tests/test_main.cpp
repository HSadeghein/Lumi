// The doctest runner. Each test_*.cpp holds the cases for one area; run them
// all with `ctest --test-dir build` or the lumi_tests executable directly
// (`lumi_tests --help` lists filters such as -tc="collision*").
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
