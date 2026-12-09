#pragma once

// Test-only environment hooks.
//
// A few environment variables change plug-in behaviour for probes and
// controls (forcing a polling worker, self-test logging, receipt files). They
// must not exist in a shipping bundle, where any host process environment
// could reach them. NODAL_TEST_ENV(name) reads the variable only when the
// build defines NODAL_TEST_HOOKS=1 (CMake option NODAL_TEST_HOOKS, off by
// default); otherwise it is a null pointer and the variable name is not even
// compiled into the binary. tools/pulp/compliance/package_audit.py rejects a
// bundle that contains any of these names.
//
// Data-location overrides (ROM, preset, layout and skin-variable paths) are
// configuration, not test hooks, and keep reading std::getenv directly.

#include <cstdlib>

#ifndef NODAL_TEST_HOOKS
#define NODAL_TEST_HOOKS 0
#endif

#if NODAL_TEST_HOOKS
#define NODAL_TEST_ENV(name) std::getenv(name)
#else
#define NODAL_TEST_ENV(name) (static_cast<const char*>(nullptr))
#endif
