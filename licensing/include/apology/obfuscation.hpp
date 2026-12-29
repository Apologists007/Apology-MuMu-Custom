#pragma once

#if defined(APOLOGY_EXPERIMENTAL_OBFUSCATION)
#if !defined(__clang__)
#error The experimental obfuscation profile requires xollvm clang-cl
#endif
#define APOLOGY_OBFUSCATE [[clang::annotate("obf: sdiff(prob=35,maxSites=12), split(num=3)")]] __declspec(noinline)
#else
#define APOLOGY_OBFUSCATE
#endif
