// bionic ships its own <xlocale.h> (it defines locale_t, and <time.h> and <locale.h> include it).
// This directory comes first on the include path, so a header with that name must pass the
// include on to the real one rather than replace it: an earlier version of this file replaced it,
// locale_t was never defined, and every runtime file that includes compat.h failed in the NDK's
// own headers. Nothing else is needed: the *_l functions live in <wctype.h>, <wchar.h>, <string.h>.
#include_next <xlocale.h>
