// Test assertions also run setup and cleanup, even in a release build.
// Keep the production translation units' NDEBUG setting unchanged.
#undef NDEBUG
#include <assert.h>
