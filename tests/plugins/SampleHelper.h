#pragma once

// A plain shared library (not a plugin) that the sample plugin depends on,
// like a gzip plugin would depend on zlib. It lies next to the plugin.

#ifdef _WIN32
#  ifdef WPLUS_SAMPLE_HELPER_BUILD
#    define WPLUS_SAMPLE_HELPER_API __declspec(dllexport)
#  else
#    define WPLUS_SAMPLE_HELPER_API __declspec(dllimport)
#  endif
#else
#  define WPLUS_SAMPLE_HELPER_API __attribute__((visibility("default")))
#endif

extern "C" WPLUS_SAMPLE_HELPER_API int wplus_sample_helper_answer();
