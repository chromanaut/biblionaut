// Sets options for ThreadSanitizer in the program that links this file.
// ThreadSanitizer calls the function below when the program starts. Without
// ThreadSanitizer, no code calls it.
//
// The compiler turns the copy of a whole struct into a call that
// ThreadSanitizer treats as a C library function. On Apple's systems,
// ThreadSanitizer by default ignores the memory that those functions read and
// write. It would then miss a race on any struct that is copied whole, such as
// an input event.

// NOLINTBEGIN(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
extern "C" const char* __tsan_default_options();
extern "C" const char* __tsan_default_options() { return "ignore_interceptors_accesses=0"; }
// NOLINTEND(bugprone-reserved-identifier,cert-dcl37-c,cert-dcl51-cpp,readability-identifier-naming)
