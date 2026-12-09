// Compiled into each proof executable so disabled assertions fail the build.
#ifdef NDEBUG
#error "Proof executables require assertions, including in Release builds"
#endif
