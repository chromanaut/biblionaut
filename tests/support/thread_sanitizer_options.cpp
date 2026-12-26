// Options for ThreadSanitizer, for the program that this file is linked into.
// ThreadSanitizer calls the function below when the program starts; without
// ThreadSanitizer, nothing calls it.
//
// The compiler turns the copy of a whole struct into a call that
// ThreadSanitizer treats as one of the C library's functions. On Apple's
// systems it ignores what those functions read and write unless told
// otherwise, and so would miss a race on anything that is copied whole, as an
// input event is.

// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" const char* __tsan_default_options();
extern "C" const char* __tsan_default_options() { return "ignore_interceptors_accesses=0"; }
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
