// The runtime and the lifted SPU code are built for x86-64-v3 (AVX2, FMA; Intel 2013, AMD 2015 and newer): said in words instead of a crash.
#include <windows.h>

namespace {
const bool checked = [] {
    if (IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE)) return true;
    MessageBoxW(nullptr, L"This PC's processor is too old for this port: it needs AVX2 (Intel Core 4th generation, AMD Ryzen or newer).", L"Afrika", MB_ICONERROR);
    ExitProcess(3);
}();
}  // namespace
