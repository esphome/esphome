#pragma once

// Defines the word-only IRAM features the build turned on (cg.request_word_only_iram); nothing when none were
// requested or none fit.
#if __has_include("word_only_features.h")
#include "word_only_features.h"
#endif
