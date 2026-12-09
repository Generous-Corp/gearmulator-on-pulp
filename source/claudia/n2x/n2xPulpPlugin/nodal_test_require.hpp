#pragma once

// A check that aborts in every build type. assert() compiles out under NDEBUG
// (Release), so a test that relies on it can never fail where it is run, and an
// expression with a side effect inside it is not even evaluated.
#include <cstdio>
#include <cstdlib>

#define NODAL_REQUIRE(...)                                                          \
  do {                                                                              \
    if (!(__VA_ARGS__)) {                                                           \
      std::fprintf(stderr, "REQUIRE failed: %s (%s:%d)\n", #__VA_ARGS__, __FILE__,  \
                   __LINE__);                                                       \
      std::abort();                                                                 \
    }                                                                               \
  } while (false)
