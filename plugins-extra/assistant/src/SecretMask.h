#pragma once

// The masking of secrets lives in the plugin API's helpers, shared with w+'s command line.
#include <wplus/SecretMask.h>

namespace assistant {
using SecretMask = wplus::SecretMask;
}
