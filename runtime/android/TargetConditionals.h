// Android builds reuse the runtime's "mobile" code paths, which the source
// selects with TARGET_OS_IPHONE: no Cocoa window, gl4es over OpenGL ES, an
// offline Steam stub, no shell-outs, no Mach-O plugins. The objects those
// paths need (runtime/ios/*.m) have C ports in runtime/android/.
#pragma once
#define TARGET_OS_IPHONE 1
#define TARGET_OS_IOS 1
#define TARGET_OS_SIMULATOR 0
#define TARGET_OS_OSX 0
#define TARGET_OS_MAC 0
