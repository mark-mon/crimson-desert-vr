#pragma once
// Screenshots (CDVR 1.1): PNG files in <game>\CDVR\screenshots, written on a worker thread. See shot.cpp.
#include <atomic>
#include <cstdint>
#include <string>
#include <dxgiformat.h>

namespace shot {
void Request();     // hotkey / panel: take a screenshot of the next VR frame
bool Pending();
bool Take();        // xr_screen: consume the request for this frame
std::wstring NextPath();
// a new folder <game>\CDVR\<prefix>_<date>_<time> (panel dump); the last one made is DumpDir()
std::wstring NewFolder(const wchar_t* prefix);
std::wstring DumpDir();
// rows[i]: the first row of image i (all images w x h, rowPitch bytes apart); saved side by side (nImages 1 or 2)
bool SaveAsync(const std::wstring& path, const uint8_t* const* rows, unsigned rowPitch, unsigned w, unsigned h, int format, int nImages);
}  // namespace shot
