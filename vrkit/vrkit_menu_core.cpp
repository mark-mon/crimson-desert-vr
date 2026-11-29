// vrkit menu core - CDVR "Crimson" theme.
// Renderer-independent part of the in-headset VR panel: ImGui context, input (open / close, navigation, mouse,
// hotkey capture) and the layout. Same behaviour and controls as the GOTGVR panel this is based on (tabs, sections,
// hotkey rows, button rows, the mouse pointer); the look is drawn for Crimson Desert: a semi-transparent black
// plate, a gold double frame with filigree corners, gold type in the game's Roman-inscription style (Cinzel /
// Marcellus, embedded, OFL), gold tabs glowing cyan, semi-transparent black plate, drifting gold dust. Everything is drawn from shapes - no game artwork.
#include "vrkit_menu_core.h"
#include "vrkit_options.h"
#include <windows.h>
#include <vector>
#include <algorithm>
#include <cfloat>
#include <cctype>
#include <string>
#include <cmath>
#include <cstring>
#include "imgui.h"
#include "vrkit_fonts.inc"

// real time in 100 ns (speed hacks rewrite QueryPerformanceCounter; the interrupt-time clock keeps real time)
static void RealQpc(LARGE_INTEGER* c) { ULONGLONG t = 0; QueryUnbiasedInterruptTime(&t); c->QuadPart = (LONGLONG)t; }

namespace vrkit { namespace menu { namespace core {

namespace {
Settings g_s;
ImGuiContext* g_im = nullptr;
bool g_open = false;
int g_page = 0, g_sel = 0;
bool g_hkX = false;   // hotkey row: the X (unbind) button in front of the keycaps has the pad / keyboard focus
LARGE_INTEGER g_qpf, g_last;
ImFont* g_fBody = nullptr; ImFont* g_fTitle = nullptr; ImFont* g_fSmall = nullptr; ImFont* g_fHead = nullptr;
float g_anim = 0.f;          // seconds the menu has been drawn (pulse, shimmer, dust)
float g_selY = -1.f;         // animated selection bar position
float g_tabX = -1.f, g_tabW = 0.f;   // animated active-tab underline
int g_capOpt = -1;           // hotkey row capturing a new binding (index into Options::All), -1 = none
float g_capFlash = 0.f;      // "bound" flash after a capture
int g_capDoneOpt = -1;
float g_openAnim = 0.f;      // 0 -> 1 when the panel opens (fade / slide in)
// mouse hit areas, collected while drawing (used on the next frame's input)
struct Hit { float x0, y0, x1, y1; int kind; int idx; float v0, v1; };   // kind: 0 tab, 1 row, 2 value bar, 3 close, 4 hotkey X (unbind), 5 button (v0 = which)
std::vector<Hit> g_hits;
// panel dump (StartDump): page, shot within the page (scroll step), time the shot was set up, frame ready to capture
struct Dump { bool active = false, ready = false, lastOfPage = false; int page = 0, shot = 0; double t0 = 0;
              int savedPage = 0, savedSel = 0; bool savedOpen = false; } g_dump;
double NowS() { LARGE_INTEGER c, f; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (double)c.QuadPart / (double)f.QuadPart; }

void StartCapture(int optIndex) { g_capOpt = optIndex; input::CaptureBegin(); }

std::vector<int> PageItems(int page) {
    auto& opts = Options::Get().All();
    auto pages = Options::Get().Pages();
    std::vector<int> r;
    if (pages.empty()) return r;
    page = (std::min)(page, (int)pages.size() - 1);
    for (int k = 0; k < (int)opts.size(); ++k)
        if (opts[k].page == pages[page] && (!opts[k].visible || opts[k].visible())) r.push_back(k);
    return r;
}

void Close() {
    g_open = false; g_capOpt = -1;
    input::SetBlocking(false);
    if (Options::Get().Dirty() && !g_s.configPath.empty()) {
        if (Options::Get().Save(g_s.configPath)) Log("vrkit: settings saved");
    }
}
void OpenNow() {
    g_open = true; g_openAnim = 0.f;
    input::SetBlocking(true);
    input::MouseReset(g_s.texW * 0.5f, g_s.texH * 0.5f);
}

void Navigate(uint32_t b) {
    auto pages = Options::Get().Pages();
    if (pages.empty()) return;
    int selWas = g_sel, pageWas = g_page;
    if (b & input::PagePrev) { g_page = (g_page + (int)pages.size() - 1) % (int)pages.size(); g_sel = 0; }
    if (b & input::PageNext) { g_page = (g_page + 1) % (int)pages.size(); g_sel = 0; }
    auto items = PageItems(g_page);
    if (items.empty()) return;
    int n = (int)items.size();
    if (b & input::Up) g_sel = (g_sel + n - 1) % n;
    if (b & input::Down) g_sel = (g_sel + 1) % n;
    g_sel = (std::min)(g_sel, n - 1);
    Option& o = Options::Get().All()[items[g_sel]];
    if (g_sel != selWas || g_page != pageWas || o.type != OptType::Hotkey) g_hkX = false;
    if (o.type == OptType::Hotkey) {   // hotkey row: Left = the X (unbind), Right = back to the keycaps
        if (b & input::Left) g_hkX = !o.noUnbind;
        if (b & input::Right) g_hkX = false;
        if (b & input::Accept) {
            if (g_hkX) { Options::Get().Reset(o); g_capDoneOpt = items[g_sel]; g_capFlash = 1.f; Log("vrkit: hotkey %s unbound", o.key.c_str()); }
            else StartCapture(items[g_sel]);
            return;
        }
        if (b & input::Reset) Options::Get().Reset(o);
        return;
    }
    if (b & input::Left) Options::Get().Step(o, -1);
    if (b & input::Right) Options::Get().Step(o, +1);
    if (b & input::Accept) Options::Get().Activate(o);
    if (b & input::Reset) Options::Get().Reset(o);
}
} // namespace

bool InitImGui(const Settings& s) {
    if (g_im) return true;
    g_s = s;
    input::Configure(s.input);
    input::InstallHooks();
    IMGUI_CHECKVERSION();
    g_im = ImGui::CreateContext();
    ImGui::SetCurrentContext(g_im);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; io.LogFilename = nullptr;
    io.DisplaySize = ImVec2((float)s.texW, (float)s.texH);
    // fonts: a font file the player drops next to the game (CDVR\vrkit_font.ttf / CDVR\vrkit_title_font.ttf) wins;
    // otherwise the embedded Cinzel (titles, tabs) and Marcellus (text) - the carved Roman capitals of the game's own
    // menus; Windows' Palatino / Georgia / Segoe UI if the embedded data cannot be used; ImGui's font as last resort.
    float os = s.fontOversample > 0 ? s.fontOversample : 1.f;
    std::wstring dir = s.configPath; { size_t k = dir.find_last_of(L"\\/"); dir = k == std::wstring::npos ? L"" : dir.substr(0, k + 1); }
    wchar_t win[MAX_PATH] = L"C:\\Windows"; GetWindowsDirectoryW(win, MAX_PATH);
    std::wstring fdir = std::wstring(win) + L"\\Fonts\\";
    auto fromFile = [&](std::initializer_list<std::wstring> files, float px) -> ImFont* {
        for (const std::wstring& p : files) {
            if (p.empty() || GetFileAttributesW(p.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
            char path[MAX_PATH * 3];
            WideCharToMultiByte(CP_UTF8, 0, p.c_str(), -1, path, sizeof(path), nullptr, nullptr);
            ImFontConfig fc; fc.OversampleH = 3; fc.OversampleV = 2;
            if (ImFont* f = io.Fonts->AddFontFromFileTTF(path, px * os, &fc)) return f;
        }
        return nullptr;
    };
    auto fromMem = [&](const unsigned char* data, size_t size, float px) -> ImFont* {
        ImFontConfig fc; fc.OversampleH = 3; fc.OversampleV = 2; fc.FontDataOwnedByAtlas = false;
        return io.Fonts->AddFontFromMemoryTTF((void*)data, (int)size, px * os, &fc);
    };
    // body text: Marcellus without its digits (its round 0 reads as O), Spectral's lining digits merged in
    static const ImWchar kNoDigits[] = { 0x0020, 0x002F, 0x003A, 0x00FF, 0x2010, 0x205E, 0 };
    static const ImWchar kDigits[] = { 0x0030, 0x0039, 0 };
    auto bodyMem = [&](float px) -> ImFont* {
        ImFontConfig fc; fc.OversampleH = 3; fc.OversampleV = 2; fc.FontDataOwnedByAtlas = false;
        ImFont* f = io.Fonts->AddFontFromMemoryTTF((void*)kFontBody, (int)sizeof(kFontBody), px * os, &fc, kNoDigits);
        if (!f) return nullptr;
        ImFontConfig fd; fd.OversampleH = 3; fd.OversampleV = 2; fd.FontDataOwnedByAtlas = false; fd.MergeMode = true;
        io.Fonts->AddFontFromMemoryTTF((void*)kFontDigits, (int)sizeof(kFontDigits), px * os * 1.17f, &fd, kDigits);   // same em size (Spectral's line height is 1.21 x Marcellus')
        return f;
    };
    const std::wstring user = dir.empty() ? L"" : dir + L"CDVR\\vrkit_font.ttf", userT = dir.empty() ? L"" : dir + L"CDVR\\vrkit_title_font.ttf";
    const bool haveUser = !user.empty() && GetFileAttributesW(user.c_str()) != INVALID_FILE_ATTRIBUTES;
    const bool haveUserT = !userT.empty() && GetFileAttributesW(userT.c_str()) != INVALID_FILE_ATTRIBUTES;
    g_fBody = haveUser ? fromFile({ user }, s.fontPx) : bodyMem(s.fontPx);
    if (!g_fBody) g_fBody = fromFile({ fdir + L"pala.ttf", fdir + L"georgia.ttf", fdir + L"segoeui.ttf", fdir + L"arial.ttf" }, s.fontPx);
    if (!g_fBody) { ImFontConfig fc; fc.SizePixels = s.fontPx * os; g_fBody = io.Fonts->AddFontDefault(&fc); }
    g_fSmall = haveUser ? fromFile({ user }, s.fontPx * 0.8f) : bodyMem(s.fontPx * 0.8f);
    g_fTitle = haveUserT ? fromFile({ userT }, s.fontPx * 2.1f) : fromMem(kFontTitle, sizeof(kFontTitle), s.fontPx * 2.1f);
    g_fHead = haveUserT ? fromFile({ userT }, s.fontPx * 0.86f) : fromMem(kFontTitle, sizeof(kFontTitle), s.fontPx * 0.86f);
    if (!g_fTitle) g_fTitle = fromFile({ fdir + L"palab.ttf", fdir + L"georgiab.ttf", fdir + L"seguisb.ttf" }, s.fontPx * 2.1f);
    if (!g_fHead) g_fHead = fromFile({ fdir + L"palab.ttf", fdir + L"georgiab.ttf" }, s.fontPx * 0.86f);
    if (!g_fSmall) g_fSmall = g_fBody;
    if (!g_fTitle) g_fTitle = g_fBody;
    if (!g_fHead) g_fHead = g_fBody;
    io.FontDefault = g_fBody;
    io.FontGlobalScale = 1.f / os;
    ImGuiStyle& st = ImGui::GetStyle();
    st.WindowRounding = 0.f; st.ChildRounding = 0.f; st.FrameRounding = 0.f; st.PopupRounding = 0.f; st.TabRounding = 0.f;
    st.GrabRounding = 0.f; st.ScrollbarRounding = 0.f;
    st.WindowBorderSize = 0.f; st.WindowPadding = ImVec2(0, 0);
    st.Colors[ImGuiCol_WindowBg] = ImVec4(0, 0, 0, 0);   // the plate is drawn by BuildFrame
    g_qpf.QuadPart = 10000000; RealQpc(&g_last);
    Log("vrkit: panel fonts: %s", haveUser || haveUserT ? "player's own (CDVR folder)" : "embedded Cinzel + Marcellus");
    return true;
}

void ShutdownImGui() {
    if (g_im) { ImGui::DestroyContext(g_im); g_im = nullptr; }
    g_open = false;
}

const Settings& Get() { return g_s; }

bool UpdateInput() {
    if (!g_im) return false;
    static int rehook = 0;
    if ((++rehook % 300) == 1) input::InstallHooks();   // the game may load XInput late
    uint32_t b = input::Poll();
    (void)b;
    if (g_dump.active) return true;   // panel dump: the walk owns the page and selection
    if (g_open && g_capOpt >= 0) {   // capturing a hotkey: every key / button goes to the binding, not to the menu
        auto& all = Options::Get().All();
        if (g_capOpt >= (int)all.size() || all[g_capOpt].type != OptType::Hotkey) { g_capOpt = -1; }
        else {
            Option& o = all[g_capOpt];
            input::Binding bd = input::ParseBinding(*o.s);
            int r = input::CaptureStep(bd);
            if (r != 0) {
                if (r > 0 && o.noUnbind && !bd.vk && !bd.pad) r = 0;   // a key that can never be unbound keeps its binding
                if (r > 0) { Options::Get().SetValueText(o, input::BindingText(bd)); g_capDoneOpt = g_capOpt; g_capFlash = 1.f; Log("vrkit: hotkey %s = %s", o.key.c_str(), o.s->c_str()); }
                g_capOpt = -1;
            }
        }
        ImGui::SetCurrentContext(g_im);
        return true;
    }
    if (b & input::Toggle) { if (g_open) Close(); else OpenNow(); b &= ~input::Toggle; }
    else if (g_open && (b & input::Back)) { Close(); return false; }
    if (!g_open) return false;
    Navigate(b);
    ImGui::SetCurrentContext(g_im);
    return true;
}

namespace {
// ---------------------------------------------------------------- palette: black glass, gold leaf, cyan
const ImU32 cText = IM_COL32(236, 233, 226, 255),   // off-white (the game's menu text)
            cDim = IM_COL32(156, 152, 144, 255),    // grey
            cWhite = IM_COL32(255, 253, 248, 255),
            cGold = IM_COL32(214, 176, 92, 255),    // gold leaf
            cGoldL = IM_COL32(247, 222, 150, 255),  // highlight gold
            cGoldD = IM_COL32(132, 98, 44, 255),    // shadow gold
            cCyan = IM_COL32(86, 226, 236, 255),    // tab cyan
            cCyanD = IM_COL32(28, 108, 118, 255),
            cCrimson = IM_COL32(178, 34, 42, 255),  // the game's crimson
            cBlack = IM_COL32(4, 4, 4, 255),
            cPlate = IM_COL32(9, 9, 9, 255),
            cTrack = IM_COL32(33, 33, 33, 230);
inline ImU32 Alpha(ImU32 c, float a) { unsigned al = (unsigned)((c >> IM_COL32_A_SHIFT) & 0xFF); al = (unsigned)(al * (a < 0 ? 0 : a > 1 ? 1 : a)); return (c & ~IM_COL32_A_MASK) | (al << IM_COL32_A_SHIFT); }
inline ImU32 Mix(ImU32 a, ImU32 b, float t) {
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    auto ch = [&](int sh) { float x = (float)((a >> sh) & 0xFF), y = (float)((b >> sh) & 0xFF); return (unsigned)(x + (y - x) * t + 0.5f) << sh; };
    return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | ch(IM_COL32_A_SHIFT);
}
inline float Hash(int i) { unsigned h = (unsigned)i * 2654435761u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13; return (h & 0xFFFFFF) / 16777216.f; }

float TextW(ImFont* f, float size, const char* t, float spacing = 0.f) {
    float w = f->CalcTextSizeA(size, FLT_MAX, 0.f, t).x;
    if (spacing > 0.f) { size_t n = strlen(t); if (n > 1) w += spacing * (float)(n - 1); }
    return w;
}
float SpacedText(ImDrawList* dl, ImFont* f, float size, ImVec2 p, ImU32 col, const char* t, float spacing) {
    if (spacing <= 0.f) { dl->AddText(f, size, p, col, t); return TextW(f, size, t); }
    char ch[2] = { 0, 0 };
    float x = p.x;
    for (const char* c = t; *c; ++c) {
        ch[0] = *c;
        dl->AddText(f, size, ImVec2(x, p.y), col, ch);
        x += f->CalcTextSizeA(size, FLT_MAX, 0.f, ch).x + spacing;
    }
    return x - spacing - p.x;
}
// gold-leaf letters: a vertical light -> deep gold sweep is faked per letter by a highlight pass on top, a dark
// engraving shadow below and an optional warm glow; a slow shimmer runs along the word
float GoldText(ImDrawList* dl, ImFont* f, float size, ImVec2 p, const char* t, float spacing, float glow, float phase) {
    float total = TextW(f, size, t, spacing), x = p.x; char ch[2] = { 0, 0 };
    for (const char* c = t; *c; ++c) {
        ch[0] = *c;
        float u = total > 0 ? (x - p.x) / total : 0.f;
        float sh = 0.5f + 0.5f * sinf(u * 6.2f - phase);
        sh = sh * sh * sh;
        ImU32 col = Mix(cGold, cGoldL, 0.25f + 0.65f * sh);
        if (glow > 0.f) for (int g = 1; g <= 3; g++) {
            float o = g * size * 0.03f;
            ImU32 gc = Alpha(IM_COL32(255, 196, 92, 255), glow * 0.14f / g);
            dl->AddText(f, size, ImVec2(x - o, p.y), gc, ch); dl->AddText(f, size, ImVec2(x + o, p.y), gc, ch);
            dl->AddText(f, size, ImVec2(x, p.y - o), gc, ch); dl->AddText(f, size, ImVec2(x, p.y + o), gc, ch);
        }
        dl->AddText(f, size, ImVec2(x + size * 0.03f, p.y + size * 0.045f), Alpha(cBlack, 0.85f), ch);   // engraved shadow
        dl->AddText(f, size, ImVec2(x, p.y), col, ch);
        x += f->CalcTextSizeA(size, FLT_MAX, 0.f, ch).x + spacing;
    }
    return total;
}
void Diamond(ImDrawList* dl, ImVec2 c, float r, ImU32 fill, ImU32 line = 0, float th = 1.5f) {
    ImVec2 p[4] = { ImVec2(c.x, c.y - r), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - r, c.y) };
    if (fill) dl->AddConvexPolyFilled(p, 4, fill);
    if (line) dl->AddPolyline(p, 4, line, ImDrawFlags_Closed, th);
}
// a gold rule: fades out at both ends, a diamond in the middle (or at `at`)
void GoldRule(ImDrawList* dl, float x0, float x1, float y, float a, bool diamond = true) {
    float m = (x0 + x1) * 0.5f;
    dl->AddRectFilledMultiColor(ImVec2(x0, y - 0.75f), ImVec2(m, y + 0.75f), Alpha(cGold, 0), Alpha(cGold, a), Alpha(cGold, a), Alpha(cGold, 0));
    dl->AddRectFilledMultiColor(ImVec2(m, y - 0.75f), ImVec2(x1, y + 0.75f), Alpha(cGold, a), Alpha(cGold, 0), Alpha(cGold, 0), Alpha(cGold, a));
    if (diamond) { Diamond(dl, ImVec2(m, y), 5.f, Alpha(cBlack, a), Alpha(cGoldL, a), 1.5f); Diamond(dl, ImVec2(m, y), 2.f, Alpha(cGoldL, a)); }
}
// chamfered box (cut corners, like the game's tooltip frames)
void Chamfer(ImDrawList* dl, ImVec2 a, ImVec2 b, float c, ImU32 fill, ImU32 line, float th = 1.5f) {
    ImVec2 p[8] = { ImVec2(a.x + c, a.y), ImVec2(b.x - c, a.y), ImVec2(b.x, a.y + c), ImVec2(b.x, b.y - c),
                    ImVec2(b.x - c, b.y), ImVec2(a.x + c, b.y), ImVec2(a.x, b.y - c), ImVec2(a.x, a.y + c) };
    if (fill) dl->AddConvexPolyFilled(p, 8, fill);
    if (line) dl->AddPolyline(p, 8, line, ImDrawFlags_Closed, th);
}
void Chevron(ImDrawList* dl, ImVec2 c, float r, int dir, ImU32 col, float th = 2.5f) {
    dl->AddLine(ImVec2(c.x - dir * r * 0.5f, c.y - r), ImVec2(c.x + dir * r * 0.5f, c.y), col, th);
    dl->AddLine(ImVec2(c.x + dir * r * 0.5f, c.y), ImVec2(c.x - dir * r * 0.5f, c.y + r), col, th);
}
// filigree corner: an L of two gold lines with a curl and a diamond, mirrored by (sx, sy)
void Corner(ImDrawList* dl, ImVec2 p, float s, float sx, float sy, float a) {
    ImU32 g = Alpha(cGold, a), gl = Alpha(cGoldL, a);
    dl->AddLine(ImVec2(p.x, p.y), ImVec2(p.x + sx * s, p.y), gl, 2.5f);
    dl->AddLine(ImVec2(p.x, p.y), ImVec2(p.x, p.y + sy * s), gl, 2.5f);
    dl->AddLine(ImVec2(p.x + sx * 7, p.y + sy * 7), ImVec2(p.x + sx * s * 0.62f, p.y + sy * 7), g, 1.5f);
    dl->AddLine(ImVec2(p.x + sx * 7, p.y + sy * 7), ImVec2(p.x + sx * 7, p.y + sy * s * 0.62f), g, 1.5f);
    Diamond(dl, ImVec2(p.x + sx * s * 0.62f + sx * 4, p.y + sy * 7), 2.5f, gl);   // small gems where the inner lines end
    Diamond(dl, ImVec2(p.x + sx * 7, p.y + sy * s * 0.62f + sy * 4), 2.5f, gl);
    dl->AddLine(ImVec2(p.x + sx * 7, p.y + sy * 7), ImVec2(p.x + sx * 22, p.y + sy * 22), g, 1.2f);
    Diamond(dl, ImVec2(p.x + sx * 15, p.y + sy * 15), 4.f, Alpha(cBlack, a), gl, 1.2f);
}
// segmented track (sliders): gold segments growing brighter towards the value
void Segments(ImDrawList* dl, float x0, float x1, float cy, float h, float frac, bool sel, float pulse) {
    const int N = 24; float cw = (x1 - x0) / N;
    int lit = (int)(frac * N + 0.5f);
    for (int c = 0; c < N; c++) {
        ImVec2 a(x0 + c * cw + 1, cy - h * 0.5f), b(x0 + (c + 1) * cw - 1.5f, cy + h * 0.5f);
        if (c < lit) {
            ImU32 col = Mix(cGoldD, cGoldL, (c + 0.5f) / N);
            if (c == lit - 1 && sel) col = Mix(col, cWhite, 0.4f * pulse);
            dl->AddRectFilled(a, b, col);
        } else dl->AddRectFilled(a, b, cTrack);
    }
    dl->AddRect(ImVec2(x0 - 2, cy - h * 0.5f - 2), ImVec2(x1 + 1, cy + h * 0.5f + 2), Alpha(cGoldD, 0.8f), 0, 0, 1.f);
}
} // namespace

void BuildFrame() {
    ImGui::SetCurrentContext(g_im);
    ImGuiIO& io = ImGui::GetIO();
    LARGE_INTEGER now; RealQpc(&now);
    io.DeltaTime = (std::max)(0.001f, (float)(now.QuadPart - g_last.QuadPart) / (float)g_qpf.QuadPart); g_last = now;
    g_anim += (std::min)(io.DeltaTime, 0.1f);
    g_capFlash = (std::max)(0.f, g_capFlash - io.DeltaTime * 1.2f);
    g_openAnim = (std::min)(1.f, g_openAnim + io.DeltaTime * 5.f);
    io.DisplaySize = ImVec2((float)g_s.texW, (float)g_s.texH);
    // ---------------------------------------------------------------- mouse (hit areas from the last frame)
    const input::Mouse& ms = input::PollMouse((float)g_s.texW, (float)g_s.texH, io.DeltaTime);
    {
        static float lastX = -1.f, lastY = -1.f;
        bool moved = fabsf(ms.x - lastX) > 0.5f || fabsf(ms.y - lastY) > 0.5f; lastX = ms.x; lastY = ms.y;
        auto itemsNow = PageItems(g_page);
        if (ms.visible && g_capOpt < 0) {
            const Hit* row = nullptr; const Hit* bar = nullptr; const Hit* tab = nullptr; const Hit* cls = nullptr; const Hit* unb = nullptr; const Hit* btn = nullptr;
            for (const Hit& h : g_hits) {
                if (ms.x < h.x0 || ms.x > h.x1 || ms.y < h.y0 || ms.y > h.y1) continue;
                if (h.kind == 0) tab = &h; else if (h.kind == 1) row = &h; else if (h.kind == 2) bar = &h; else if (h.kind == 3) cls = &h; else if (h.kind == 4) unb = &h; else if (h.kind == 5) btn = &h;
            }
            int n = (int)itemsNow.size();
            if (row && moved && row->idx < n) { if (g_sel != row->idx) g_hkX = false; g_sel = row->idx; }
            if (moved) { if (unb && unb->idx < n) g_hkX = true; else if (row) g_hkX = false; }
            if (ms.wheel && n) { g_sel -= ms.wheel; g_sel = g_sel < 0 ? 0 : g_sel >= n ? n - 1 : g_sel; }
            auto& all = Options::Get().All();
            static int dragRow = -1;   // a slider drag stays on the slider it started on
            if (!ms.left) dragRow = -1;
            else if (ms.leftPressed) dragRow = bar ? bar->idx : -2;
            if (bar && ms.left && bar->idx < n && dragRow == bar->idx) {   // click / drag on a slider sets the value where the pointer is
                g_sel = bar->idx;
                Option& o = all[itemsNow[bar->idx]];
                float t = (ms.x - bar->v0) / (std::max)(1.f, bar->v1 - bar->v0); t = t < 0 ? 0 : t > 1 ? 1 : t;
                Options::Get().SetNumber(o, o.minV + t * (o.maxV - o.minV));
            } else if (ms.leftPressed || ms.rightPressed) {
                int dir = ms.leftPressed ? +1 : -1;
                if (cls) { Close(); }
                else if (unb && unb->idx < n && dir > 0) {
                    g_sel = unb->idx; g_hkX = true;
                    Option& o = all[itemsNow[unb->idx]];
                    if (o.type == OptType::Hotkey) { Options::Get().Reset(o); g_capDoneOpt = itemsNow[unb->idx]; g_capFlash = 1.f; Log("vrkit: hotkey %s unbound", o.key.c_str()); }
                }
                else if (btn && btn->idx < n && dir > 0) {
                    g_sel = btn->idx;
                    Option& o = all[itemsNow[btn->idx]];
                    if (o.type == OptType::Buttons) { o.btnSel = (int)btn->v0; Options::Get().Activate(o); }
                }
                else if (tab) { g_page = tab->idx; g_sel = 0; }
                else if (row && row->idx < n) {
                    g_sel = row->idx;
                    Option& o = all[itemsNow[row->idx]];
                    if (o.type == OptType::Hotkey) { if (dir > 0) StartCapture(itemsNow[row->idx]); else Options::Get().Reset(o); }
                    else if (o.type == OptType::Buttons) { /* the row itself: select only - its buttons are clicked */ }
                    else if (o.type == OptType::Action || o.type == OptType::Bool) { if (dir > 0 || o.type == OptType::Bool) Options::Get().Activate(o); }
                    else Options::Get().Step(o, dir);
                }
            }
        } else if (g_capOpt >= 0 && ms.rightPressed) g_capOpt = -1;   // right click cancels a hotkey capture
        g_hits.clear();
    }
    if (!g_open) { ImGui::NewFrame(); ImGui::Render(); return; }
    ImGui::NewFrame();
    const float W = (float)g_s.texW, H = (float)g_s.texH, fp = g_s.fontPx, pad = fp * 1.15f;
    ImGui::SetNextWindowPos(ImVec2(0, 0)); ImGui::SetNextWindowSize(ImVec2(W, H));
    ImGui::Begin("##vrkit", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float fs = fp, sm = fp * 0.8f, ttl = fp * 2.1f;
    const float pulse = 0.75f + 0.25f * sinf(g_anim * 3.0f);
    const float bgA = g_s.backgroundAlpha;
    const float oa = 0.35f + 0.65f * g_openAnim;   // open fade
    const float m = 10.f;

    // ---------------------------------------------------------------- plate: semi-transparent black, like the game's own
    // menu panels (Pearl Abyss's Pywel UI: black glass over the world, hairline gold rules, diamond studs, a faint
    // engraved Abyss ring behind the title). Opacity: Screen tab -> VR panel opacity.
    ImVec2 p0(m, m), p1(W - m, H - m);
    Chamfer(dl, p0, p1, 26.f, IM_COL32(0, 0, 0, (int)((std::min)(1.f, bgA * 1.08f) * 255 * oa)), 0);
    {   // a slightly deeper black towards the edges, so the text area reads as one pane
        dl->AddRectFilledMultiColor(ImVec2(p0.x + 1, p0.y + 26), ImVec2(p0.x + W * 0.14f, p1.y - 26), IM_COL32(0, 0, 0, (int)(90 * bgA)), 0, 0, IM_COL32(0, 0, 0, (int)(90 * bgA)));
        dl->AddRectFilledMultiColor(ImVec2(p1.x - W * 0.14f, p0.y + 26), ImVec2(p1.x - 1, p1.y - 26), 0, IM_COL32(0, 0, 0, (int)(90 * bgA)), IM_COL32(0, 0, 0, (int)(90 * bgA)), 0);
        // the faintest gold breath along the top (light catching the frame), none at the bottom
        dl->AddRectFilledMultiColor(ImVec2(p0.x + 26, p0.y + 2), ImVec2(p1.x - 26, p0.y + 90), Alpha(cGold, 0.035f * bgA * oa), Alpha(cGold, 0.035f * bgA * oa), 0, 0);
    }
    {   // the Abyss ring: an engraved compass behind the title (concentric gold hairlines, 24 ticks, 4 diamond points)
        const ImVec2 c(W * 0.5f, pad * 0.75f + ttl * 0.4f);
        const float R = ttl * 1.55f, a = 0.10f * oa;
        const float rot = g_anim * 0.05f;
        dl->AddCircle(c, R, Alpha(cGold, a), 96, 1.2f);
        dl->AddCircle(c, R * 0.86f, Alpha(cGold, a * 0.7f), 96, 1.f);
        dl->AddCircle(c, R * 1.12f, Alpha(cGold, a * 0.45f), 96, 1.f);
        for (int k = 0; k < 24; k++) {
            const float t = rot + k * 6.2831853f / 24.f, r0 = (k % 6 == 0) ? R * 0.80f : R * 0.86f;
            dl->AddLine(ImVec2(c.x + cosf(t) * r0, c.y + sinf(t) * r0), ImVec2(c.x + cosf(t) * R, c.y + sinf(t) * R), Alpha(cGold, a), 1.f);
        }
        for (int k = 0; k < 4; k++) {
            const float t = -rot + k * 1.5707963f;
            Diamond(dl, ImVec2(c.x + cosf(t) * R * 1.12f, c.y + sinf(t) * R * 1.12f), 4.f, Alpha(cGoldL, a * 1.6f));
        }
    }
    // drifting gold dust: a few motes rising slowly, catching the light
    for (int i = 0; i < 34; i++) {
        float sp = 8.f + Hash(i + 11) * 18.f;
        float x = p0.x + 30 + fmodf(Hash(i) * (W - 2 * m - 60) + sinf(g_anim * 0.4f + i) * 18.f + g_anim * (4.f + Hash(i + 5) * 6.f), W - 2 * m - 60);
        float y = p1.y - 30 - fmodf(Hash(i + 977) * (H - 60) + g_anim * sp, H - 2 * m - 60);
        float tw = 0.4f + 0.6f * (0.5f + 0.5f * sinf(g_anim * (1.1f + Hash(i + 31) * 2.f) + Hash(i + 7) * 6.28f));
        float sz = 0.7f + Hash(i + 501) * 1.3f;
        dl->AddCircleFilled(ImVec2(x, y), sz, Alpha(Hash(i + 3) < 0.3f ? cGoldL : cGold, tw * 0.24f * oa), 8);
    }
    // the gold frame: a bright outer line, a thin inner line, diamond studs at the middle of each edge (the game's
    // dialog frames) and filigree corners; a light runs along the top edge
    Chamfer(dl, ImVec2(p0.x + 1, p0.y + 1), ImVec2(p1.x - 1, p1.y - 1), 26.f, 0, Alpha(cGold, 0.95f * oa), 2.5f);
    Chamfer(dl, ImVec2(p0.x + 8, p0.y + 8), ImVec2(p1.x - 8, p1.y - 8), 20.f, 0, Alpha(cGoldD, 0.9f * oa), 1.f);
    for (int g = 3; g >= 1; g--) Chamfer(dl, ImVec2(p0.x + 1 - g * 1.5f, p0.y + 1 - g * 1.5f), ImVec2(p1.x - 1 + g * 1.5f, p1.y - 1 + g * 1.5f), 26.f + g, 0, Alpha(IM_COL32(255, 200, 110, 255), 0.05f * (4 - g) * oa), 2.f);
    {
        const float mx = (p0.x + p1.x) * 0.5f, my = (p0.y + p1.y) * 0.5f;
        const ImVec2 studs[4] = { ImVec2(mx, p0.y + 1), ImVec2(mx, p1.y - 1), ImVec2(p0.x + 1, my), ImVec2(p1.x - 1, my) };
        for (int k = 0; k < 4; k++) {
            Diamond(dl, studs[k], 9.f, Alpha(cBlack, oa), Alpha(cGoldL, oa), 2.f);
            Diamond(dl, studs[k], 4.f, Alpha(cGold, oa));
            const bool h = k < 2;   // short flanking bars beside each stud
            for (int sgn = -1; sgn <= 1; sgn += 2) {
                const ImVec2 q0 = h ? ImVec2(studs[k].x + sgn * 14.f, studs[k].y) : ImVec2(studs[k].x, studs[k].y + sgn * 14.f);
                const ImVec2 q1 = h ? ImVec2(studs[k].x + sgn * 46.f, studs[k].y) : ImVec2(studs[k].x, studs[k].y + sgn * 46.f);
                dl->AddLine(q0, q1, Alpha(cGoldL, 0.9f * oa), 3.f);
                Diamond(dl, q1, 2.5f, Alpha(cGoldL, oa));
            }
        }
    }
    Corner(dl, ImVec2(p0.x + 18, p0.y + 18), 74.f, 1, 1, oa); Corner(dl, ImVec2(p1.x - 18, p0.y + 18), 74.f, -1, 1, oa);
    Corner(dl, ImVec2(p0.x + 18, p1.y - 18), 74.f, 1, -1, oa); Corner(dl, ImVec2(p1.x - 18, p1.y - 18), 74.f, -1, -1, oa);
    {   // light sweep on the top edge
        float span = p1.x - p0.x - 120.f, sx = p0.x + 60 + fmodf(g_anim * 140.f, span);
        dl->AddRectFilledMultiColor(ImVec2(sx - 90, p0.y), ImVec2(sx, p0.y + 3), Alpha(cGoldL, 0), Alpha(cGoldL, 0.9f), Alpha(cGoldL, 0.9f), Alpha(cGoldL, 0));
        dl->AddRectFilledMultiColor(ImVec2(sx, p0.y), ImVec2(sx + 90, p0.y + 3), Alpha(cGoldL, 0.9f), Alpha(cGoldL, 0), Alpha(cGoldL, 0), Alpha(cGoldL, 0.9f));
    }

    // ---------------------------------------------------------------- title: CRIMSON DESERT + crimson VR seal + status
    float y = pad * 0.75f;
    {
        const char* t1 = "CRIMSON DESERT";
        float tw = TextW(g_fTitle, ttl * 0.78f, t1, ttl * 0.06f);
        float sc = ttl * 0.42f;
        float x = (W - (tw + sc * 2.7f)) * 0.5f;   // title + seal centred
        GoldText(dl, g_fTitle, ttl * 0.78f, ImVec2(x, y), t1, ttl * 0.06f, 0.8f * pulse, g_anim * 1.2f);
        // the seal: a crimson diamond with "VR" in gold
        float sx = x + tw + sc * 1.35f, sy = y + ttl * 0.40f;
        GoldRule(dl, pad + 40.f, x - 20.f, sy, 0.7f * oa, false);
        GoldRule(dl, sx + sc + 20.f, W - pad - 40.f, sy, 0.7f * oa, false);
        for (int g = 3; g >= 1; g--) Diamond(dl, ImVec2(sx, sy), sc + g * 2.5f, Alpha(cGold, 0.08f * (4 - g) * pulse));
        Diamond(dl, ImVec2(sx, sy), sc, IM_COL32(2, 2, 2, 240), cGoldL, 2.f);
        Diamond(dl, ImVec2(sx, sy), sc * 0.78f, 0, Alpha(cGold, 0.7f), 1.f);
        float vw = TextW(g_fHead, fs * 0.92f, "VR");
        dl->AddText(g_fHead, fs * 0.92f, ImVec2(sx - vw * 0.5f, sy - fs * 0.5f), cGoldL, "VR");
        y += ttl * 0.86f;
        if (g_s.statusLine) {   // status: a chamfered black plate centred under the title
            std::string st = g_s.statusLine(); for (auto& c : st) c = (char)toupper((unsigned char)c);
            float ss = sm * 0.9f, stw = TextW(g_fSmall, ss, st.c_str(), ss * 0.06f);
            float maxW = W - 2 * pad - 60.f; if (stw > maxW) { ss *= maxW / stw; stw = maxW; }
            float bw = stw + ss * 3.0f, bx0 = (W - bw) * 0.5f, bx1 = bx0 + bw, by0 = y + 2.f, by1 = by0 + ss * 1.6f;
            Chamfer(dl, ImVec2(bx0, by0), ImVec2(bx1, by1), 7.f, IM_COL32(4, 4, 4, 215), Alpha(cGoldD, 0.95f), 1.2f);
            dl->AddCircleFilled(ImVec2(bx0 + ss * 0.95f, (by0 + by1) * 0.5f), ss * 0.2f, Alpha(cGoldL, pulse), 12);
            SpacedText(dl, g_fSmall, ss, ImVec2(bx0 + ss * 1.75f, by0 + (by1 - by0 - ss) * 0.5f - 1), cGoldL, st.c_str(), ss * 0.06f);
            y = by1 + ss * 0.55f;
        }
        GoldRule(dl, pad, W - pad, y, 0.9f * oa);
        y += fs * 0.62f;
    }

    // ---------------------------------------------------------------- tabs: gold-leaf letters on black, glowing cyan
    // (the cyan of the game's Abyss light); the active tab glows brightest and carries the gliding gold underline
    auto pages = Options::Get().Pages();
    {
        ImFont* tf = g_fHead; float ts = fs * 0.80f, sp = ts * 0.10f, gap = 8.f;
        float total = 0; std::vector<std::string> ups;
        for (auto& pg : pages) { std::string up = pg; for (auto& c : up) c = (char)toupper((unsigned char)c); ups.push_back(up); total += TextW(tf, ts, up.c_str(), sp) + ts * 1.7f + gap; }
        float avail = W - 2 * pad;
        if (total > avail) { float sc = avail / total; ts *= sc; sp *= sc; }
        float tot2 = 0; for (auto& u : ups) tot2 += TextW(tf, ts, u.c_str(), sp) + ts * 1.7f + gap;
        float x = pad + (avail - (tot2 - gap)) * 0.5f, th = ts * 1.85f;   // centred row
        float actX = 0, actW = 0;
        // cyan glow behind a word: the letters drawn soft and wide in cyan, then the gold letters on top
        auto glowText = [&](ImVec2 p, const char* t, float strength) {
            char ch[2] = { 0, 0 };
            for (int ring = 3; ring >= 1; ring--) {
                const float o = ring * ts * 0.045f;
                const ImU32 gc = Alpha(cCyan, strength * 0.16f / ring);
                float cx = p.x;
                for (const char* c = t; *c; ++c) {
                    ch[0] = *c;
                    for (int d = 0; d < 8; d++) {
                        const float an = d * 0.7853982f;
                        dl->AddText(tf, ts, ImVec2(cx + cosf(an) * o, p.y + sinf(an) * o), gc, ch);
                    }
                    cx += tf->CalcTextSizeA(ts, FLT_MAX, 0.f, ch).x + sp;
                }
            }
        };
        for (int p = 0; p < (int)ups.size(); ++p) {
            float w = TextW(tf, ts, ups[p].c_str(), sp) + ts * 1.7f;
            ImVec2 a0(x, y), a1(x + w, y + th);
            g_hits.push_back({ a0.x, a0.y, a1.x, a1.y, 0, p, 0, 0 });
            bool hot = ms.visible && ms.x >= a0.x && ms.x <= a1.x && ms.y >= a0.y && ms.y <= a1.y;
            const ImVec2 tp(x + ts * 0.85f, y + (th - ts) * 0.5f);
            if (p == g_page) {
                actX = x; actW = w;
                // cyan halo around the tab, a black face with a cyan underglow, gold edge, gold-leaf letters
                for (int g = 4; g >= 1; g--) Chamfer(dl, ImVec2(a0.x - g * 2.2f, a0.y - g * 2.2f), ImVec2(a1.x + g * 2.2f, a1.y + g * 2.2f), 8.f + g, 0, Alpha(cCyan, 0.085f * (5 - g) * pulse), 2.2f);
                Chamfer(dl, a0, a1, 8.f, IM_COL32(2, 8, 10, 235), 0);
                dl->AddRectFilledMultiColor(ImVec2(a0.x + 4, a0.y + th * 0.40f), ImVec2(a1.x - 4, a1.y - 1), 0, 0, Alpha(cCyan, 0.30f * pulse), Alpha(cCyan, 0.30f * pulse));
                Chamfer(dl, a0, a1, 8.f, 0, Alpha(cGoldL, 0.95f), 1.6f);
                glowText(tp, ups[p].c_str(), 1.15f * pulse);
                GoldText(dl, tf, ts, tp, ups[p].c_str(), sp, 0.f, g_anim * 1.5f);
                Diamond(dl, ImVec2(a0.x + ts * 0.40f, (a0.y + a1.y) * 0.5f), 2.6f, Alpha(cCyan, pulse));
                Diamond(dl, ImVec2(a1.x - ts * 0.40f, (a0.y + a1.y) * 0.5f), 2.6f, Alpha(cCyan, pulse));
            } else {
                Chamfer(dl, a0, a1, 8.f, hot ? IM_COL32(4, 14, 16, 225) : IM_COL32(0, 0, 0, 170), Alpha(hot ? cCyan : cGoldD, hot ? 0.85f : 0.75f), 1.3f);
                glowText(tp, ups[p].c_str(), hot ? 1.0f : 0.70f);
                SpacedText(dl, tf, ts, ImVec2(tp.x + ts * 0.03f, tp.y + ts * 0.045f), Alpha(cBlack, 0.85f), ups[p].c_str(), sp);
                SpacedText(dl, tf, ts, tp, hot ? cGoldL : cGold, ups[p].c_str(), sp);
            }
            x += w + gap;
        }
        if (g_tabX < 0) { g_tabX = actX; g_tabW = actW; }
        g_tabX += (actX - g_tabX) * (std::min)(1.f, io.DeltaTime * 16.f); g_tabW += (actW - g_tabW) * (std::min)(1.f, io.DeltaTime * 16.f);
        dl->AddRectFilledMultiColor(ImVec2(g_tabX + 6, y + th + 3), ImVec2(g_tabX + g_tabW - 6, y + th + 9), Alpha(cCyan, 0.25f * pulse), Alpha(cCyan, 0.25f * pulse), 0, 0);
        dl->AddRectFilled(ImVec2(g_tabX + 6, y + th + 4), ImVec2(g_tabX + g_tabW - 6, y + th + 6.5f), Alpha(cGoldL, 0.95f));   // gold underline glides to the active tab
        Diamond(dl, ImVec2(g_tabX + g_tabW * 0.5f, y + th + 5.2f), 4.f, cGoldL);
        y += th + fs * 0.62f;
    }

    // ---------------------------------------------------------------- option rows
    auto items = PageItems(g_page);
    auto& opts = Options::Get().All();
    const float rowH = fs * 1.28f, listTop = y + fs * 0.05f, listBottom = H - fs * 6.9f;
    const float hdrH = fs * 1.45f;
    std::vector<float> rowY(items.size()); std::vector<char> hasHdr(items.size(), 0);
    float total = 0.f;
    for (size_t r = 0; r < items.size(); ++r) {
        const std::string& g = opts[items[r]].group;
        if (!g.empty() && (r == 0 || opts[items[r - 1]].group != g)) { hasHdr[r] = 1; total += hdrH; }
        rowY[r] = total; total += rowH;
    }
    const float listH = listBottom - listTop;
    if (g_dump.active) {   // panel dump: shot k shows the list from k * (a screen less two rows) down
        const float target = g_dump.shot * (std::max)(rowH, listH - rowH * 2.f);
        int sel = 0;
        if (g_dump.shot > 0)
            for (sel = 0; sel + 1 < (int)items.size() && rowY[sel] + rowH * 0.5f - listH * 0.5f < target; ++sel) {}
        g_sel = sel;
        g_dump.lastOfPage = total <= listH || target >= total - listH - 0.5f || sel + 1 >= (int)items.size();
        if (NowS() - g_dump.t0 >= 0.6) g_dump.ready = true;   // tab underline / selection bar have settled
    }
    float scroll = 0.f;
    if (total > listH && g_sel >= 0 && g_sel < (int)items.size()) {
        scroll = rowY[g_sel] + rowH * 0.5f - listH * 0.5f;
        scroll = (std::max)(0.f, (std::min)(scroll, total - listH));
    }
    const float rx0 = pad * 0.85f, rx1 = W - pad - 6.f;
    const float valR = W - pad - fs * 0.7f, valW = W * 0.33f;
    dl->PushClipRect(ImVec2(0, listTop - 2), ImVec2(W, listBottom + 2), true);
    for (int r = 0; r < (int)items.size(); ++r) {
        if (rowY[r] + rowH < scroll || rowY[r] - (hasHdr[r] ? hdrH : 0) > scroll + listH) continue;
        Option& o = opts[items[r]];
        float ry = listTop + rowY[r] - scroll, cy = ry + rowH * 0.5f;
        if (hasHdr[r]) {   // section: "--- <> SECTION <> ---------" in gold small caps
            float hy = ry - hdrH * 0.48f;
            std::string g = o.group; for (auto& c : g) c = (char)toupper((unsigned char)c);
            float hs = fs * 0.74f;
            float gw = TextW(g_fHead, hs, g.c_str(), hs * 0.14f), gx = rx0 + fs * 1.1f;
            Diamond(dl, ImVec2(rx0 + fs * 0.45f, hy), 4.5f, Alpha(cBlack, 0.95f), cGoldL, 1.4f);
            SpacedText(dl, g_fHead, hs, ImVec2(gx, hy - hs * 0.56f), cGold, g.c_str(), hs * 0.14f);
            float lx0 = gx + gw + fs * 0.5f, lx1 = rx1;
            if (lx1 > lx0) dl->AddRectFilledMultiColor(ImVec2(lx0, hy - 0.75f), ImVec2(lx1, hy + 0.75f), Alpha(cGold, 0.85f), Alpha(cGold, 0.0f), Alpha(cGold, 0.0f), Alpha(cGold, 0.85f));
        }
        { float hy0 = (std::max)(ry + 2.f, listTop), hy1 = (std::min)(ry + rowH - 2.f, listBottom);
          if (hy1 > hy0) g_hits.push_back({ rx0, hy0, rx1, hy1, 1, r, 0, 0 }); }
        bool sel = r == g_sel;
        if (sel) {   // a bar of gold light fading to the right, a gold edge and a pointer
            if (g_selY < 0.f || fabsf(g_selY - ry) > rowH * 6) g_selY = ry;
            g_selY += (ry - g_selY) * (std::min)(1.f, io.DeltaTime * 18.f);
            float y0 = g_selY + 2, y1 = g_selY + rowH - 2;
            dl->AddRectFilledMultiColor(ImVec2(rx0, y0), ImVec2(rx1, y1), Alpha(IM_COL32(255, 255, 255, 255), 0.15f * pulse), Alpha(IM_COL32(255, 255, 255, 255), 0.02f),
                                        Alpha(IM_COL32(255, 255, 255, 255), 0.02f), Alpha(IM_COL32(255, 255, 255, 255), 0.15f * pulse));
            dl->AddLine(ImVec2(rx0, y0), ImVec2(rx1, y0), Alpha(cGold, 0.55f), 1.f);
            dl->AddLine(ImVec2(rx0, y1), ImVec2(rx1, y1), Alpha(cGold, 0.55f), 1.f);
            dl->AddRectFilled(ImVec2(rx0, y0), ImVec2(rx0 + 4, y1), cGoldL);
            Diamond(dl, ImVec2(rx0 + 16, (y0 + y1) * 0.5f), 5.f, cGoldL, Alpha(cWhite, 0.9f), 1.f);
            {   // shimmer running along the bar
                float sx = rx0 + fmodf(g_anim * 260.f, (rx1 - rx0) + 300.f) - 150.f;
                float sx0 = (std::max)(rx0, sx - 60.f), sx1 = (std::min)(rx1, sx + 60.f);
                if (sx1 > sx0) dl->AddRectFilledMultiColor(ImVec2(sx0, y0), ImVec2(sx1, y1), Alpha(cGoldL, 0.0f), Alpha(cGoldL, 0.10f), Alpha(cGoldL, 0.10f), Alpha(cGoldL, 0.0f));
            }
        } else if (r & 1) dl->AddRectFilled(ImVec2(rx0, ry + 2), ImVec2(rx1, ry + rowH - 2), IM_COL32(255, 255, 255, 6));
        dl->AddText(g_fBody, fs, ImVec2(pad + fs * 1.05f, cy - fs * 0.54f), sel ? cWhite : cText, o.label.c_str());

        float x1 = valR;
        switch (o.type) {
        case OptType::Bool: {   // a gold switch: black track, gold knob; ON lights the track
            bool on = o.b && *o.b;
            float tw = fs * 2.3f, th = fs * 0.88f, x0 = x1 - tw, y0 = cy - th * 0.5f;
            dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y0 + th), on ? Mix(cGoldD, cGold, 0.55f) : IM_COL32(19, 19, 19, 235), th * 0.5f);
            if (on) dl->AddRectFilledMultiColor(ImVec2(x0 + th * 0.3f, y0 + 1), ImVec2(x1 - th * 0.3f, y0 + th * 0.45f), Alpha(cWhite, 0.22f), Alpha(cWhite, 0.22f), 0, 0);
            dl->AddRect(ImVec2(x0, y0), ImVec2(x1, y0 + th), on ? Alpha(cGoldL, 0.95f) : Alpha(cGoldD, 0.9f), th * 0.5f, 0, 1.5f);
            float kr = th * 0.36f, kx = on ? x1 - th * 0.5f : x0 + th * 0.5f;
            if (on) dl->AddCircleFilled(ImVec2(kx, cy), kr * 1.7f, Alpha(cGoldL, 0.20f * pulse), 20);
            dl->AddCircleFilled(ImVec2(kx, cy), kr, on ? cWhite : IM_COL32(112, 112, 112, 255), 20);
            dl->AddCircle(ImVec2(kx, cy), kr, on ? cGoldD : Alpha(cBlack, 0.8f), 20, 1.2f);
            const char* t = on ? "ON" : "OFF";
            float lw = TextW(g_fHead, sm * 0.92f, t, 1.5f);
            SpacedText(dl, g_fHead, sm * 0.92f, ImVec2(x0 - lw - fs * 0.5f, cy - sm * 0.56f), on ? cGoldL : cDim, t, 1.5f);
            break;
        }
        case OptType::Int: case OptType::Float: {   // segmented gold bar, value left of it
            float v = o.type == OptType::Int ? (float)*o.i : *o.f;
            float frac = o.maxV > o.minV ? (v - o.minV) / (o.maxV - o.minV) : 0.f; frac = frac < 0 ? 0 : frac > 1 ? 1 : frac;
            float bw = valW * 0.62f, x0 = x1 - bw, h = fs * 0.5f;
            if (cy > listTop && cy < listBottom) g_hits.push_back({ x0 - 4.f, cy - h * 0.5f - fs * 0.3f, x1 + 4.f, cy + h * 0.5f + fs * 0.3f, 2, r, x0, x1 });
            Segments(dl, x0, x1, cy, h, frac, sel, pulse);
            std::string t = Options::Get().DisplayText(o);
            float tw = TextW(g_fBody, fs, t.c_str());
            float tx = x0 - tw - fs * (sel ? 1.25f : 0.6f);
            if (sel) { Chevron(dl, ImVec2(tx - fs * 0.45f, cy), fs * 0.2f, -1, cGoldL); Chevron(dl, ImVec2(x0 - fs * 0.45f, cy), fs * 0.2f, 1, cGoldL); }
            dl->AddText(g_fBody, fs, ImVec2(tx, cy - fs * 0.54f), sel ? cGoldL : cText, t.c_str());
            break;
        }
        case OptType::Choice: {   // value between chevrons + a gem per choice
            std::string t = Options::Get().DisplayText(o);
            float tw = TextW(g_fBody, fs * 0.94f, t.c_str());
            float tx = x1 - tw - (sel ? fs * 0.9f : 0.f);
            if (sel) { Chevron(dl, ImVec2(x1 - fs * 0.25f, cy), fs * 0.22f, 1, cGoldL); Chevron(dl, ImVec2(tx - fs * 0.6f, cy), fs * 0.22f, -1, cGoldL); }
            dl->AddText(g_fBody, fs * 0.94f, ImVec2(tx, cy - fs * 0.56f), sel ? cGoldL : cText, t.c_str());
            int n = (int)o.choices.size(), cur = 0;
            for (int k = 0; k < n; k++) if (o.choices[k] == *o.s) cur = k;
            if (n > 1 && n <= 12) {
                float pg = 13.f, px = tx + tw - (n - 1) * pg - 3.f, py = cy + fs * 0.62f;
                for (int k = 0; k < n; k++) Diamond(dl, ImVec2(px + k * pg, py), k == cur ? 4.2f : 2.8f, k == cur ? cGoldL : Alpha(cGoldD, 0.9f));
            }
            break;
        }
        case OptType::Hotkey: {   // two keycaps: keyboard | gamepad; while capturing a pulsing prompt
            if (g_capOpt == items[r]) {
                const char* t = "PRESS A KEY OR PAD BUTTONS...";
                float tw = TextW(g_fHead, sm * 0.92f, t, 1.2f), bw = tw + sm * 2.f, bh = sm * 1.8f, x0 = x1 - bw, y0 = cy - bh * 0.5f;
                float a = 0.55f + 0.45f * sinf(g_anim * 7.f);
                Chamfer(dl, ImVec2(x0, y0), ImVec2(x1, y0 + bh), 6.f, Alpha(cGold, a), cWhite, 1.5f);
                SpacedText(dl, g_fHead, sm * 0.92f, ImVec2(x0 + sm, cy - sm * 0.55f), cBlack, t, 1.2f);
                break;
            }
            input::Binding bd = input::ParseBinding(*o.s);
            std::string kt = input::KeyText(bd.vk, bd.mods), pt = input::PadText(bd.pad);
            bool flash = g_capDoneOpt == items[r] && g_capFlash > 0.f;
            float bh = sm * 1.7f, y0 = cy - bh * 0.5f, xr = x1;
            const std::string* parts[2] = { &pt, &kt };   // right to left: pad, keyboard
            const char* tags[2] = { "PAD", "KEY" };
            for (int k = 0; k < 2; k++) {
                bool none = *parts[k] == "none";
                std::string t = none ? "-" : *parts[k];
                float tw = TextW(g_fSmall, sm, t.c_str(), sm * 0.04f), gw = TextW(g_fHead, sm * 0.62f, tags[k], 1.f);
                float bw = (std::max)(tw + gw + sm * 2.2f, sm * 5.2f), x0 = xr - bw;
                ImU32 rim = none ? Alpha(cGoldD, 0.6f) : (k == 0 ? Alpha(cGoldL, 0.9f) : Alpha(cGold, 0.95f));
                if (flash) rim = Mix(rim, cWhite, g_capFlash);
                Chamfer(dl, ImVec2(x0, y0), ImVec2(xr, y0 + bh), 5.f, IM_COL32(6, 6, 6, 235), rim, sel ? 2.f : 1.3f);
                dl->AddText(g_fHead, sm * 0.62f, ImVec2(x0 + sm * 0.65f, cy - sm * 0.34f), none ? cDim : (k == 0 ? cGoldL : cGold), tags[k]);
                SpacedText(dl, g_fSmall, sm, ImVec2(x0 + sm * 0.7f + gw + sm * 0.5f, cy - sm * 0.58f), none ? cDim : (sel ? cWhite : cText), t.c_str(), sm * 0.04f);
                xr = x0 - sm * 0.5f;
            }
            if (!o.noUnbind) {   // the X (unbind keyboard + pad): a crimson gem in front of the keycaps - Left + A, or click it
                bool unbound = pt == "none" && kt == "none";
                float d = bh, x0 = xr - d, cx = x0 + d * 0.5f, r0 = d * 0.5f;
                bool hot = ms.visible && ms.x >= x0 - 3.f && ms.x <= xr + 3.f && ms.y >= y0 - 3.f && ms.y <= y0 + bh + 3.f;
                bool foc = (sel && g_hkX) || hot;
                if (foc) {
                    for (int g = 3; g >= 1; g--) Diamond(dl, ImVec2(cx, cy), r0 + g * sm * 0.12f, Alpha(cCrimson, 0.14f * pulse));
                    Diamond(dl, ImVec2(cx, cy), r0, Mix(cCrimson, IM_COL32(230, 60, 60, 255), 0.5f + 0.5f * sinf(g_anim * 4.f)), cGoldL, 2.f);
                } else Diamond(dl, ImVec2(cx, cy), r0, IM_COL32(9, 9, 9, 235), unbound ? Alpha(cGoldD, 0.6f) : Alpha(cCrimson, sel ? 1.f : 0.8f), sel ? 2.f : 1.5f);
                float k = r0 * 0.32f, th = foc ? 3.f : 2.2f;
                ImU32 xc = foc ? cWhite : unbound ? cDim : (sel ? cGoldL : Mix(cCrimson, cGoldL, 0.4f));
                dl->AddLine(ImVec2(cx - k, cy - k), ImVec2(cx + k, cy + k), xc, th);
                dl->AddLine(ImVec2(cx - k, cy + k), ImVec2(cx + k, cy - k), xc, th);
                if (cy > listTop && cy < listBottom) g_hits.push_back({ x0 - 3.f, y0 - 3.f, xr + 3.f, y0 + bh + 3.f, 4, r, 0, 0 });
            }
            break;
        }
        case OptType::Buttons: {   // right to left: the buttons, then the text box
            int nb = (int)o.buttonLabels.size();
            float bh = sm * 1.75f, y0 = cy - bh * 0.5f, xr = x1;
            for (int k = nb - 1; k >= 0; k--) {
                const char* t = o.buttonLabels[k].c_str();
                float tw = TextW(g_fHead, sm * 0.92f, t, 1.4f), bw = tw + sm * 2.2f, x0 = xr - bw;
                bool on = sel && o.btnSel == k;
                bool hot = ms.visible && ms.x >= x0 && ms.x <= xr && ms.y >= y0 && ms.y <= y0 + bh;
                if (on || hot) Chamfer(dl, ImVec2(x0, y0), ImVec2(xr, y0 + bh), 6.f, Mix(cGold, cGoldL, 0.3f * pulse), cWhite, 1.5f);
                else Chamfer(dl, ImVec2(x0, y0), ImVec2(xr, y0 + bh), 6.f, IM_COL32(5, 5, 5, 220), Alpha(cGold, 0.85f), 1.3f);
                SpacedText(dl, g_fHead, sm * 0.92f, ImVec2(x0 + (bw - tw) * 0.5f, cy - sm * 0.55f), (on || hot) ? cBlack : cGold, t, 1.4f);
                if (cy > listTop && cy < listBottom) g_hits.push_back({ x0, y0, xr, y0 + bh, 5, r, (float)k, 0 });
                xr = x0 - sm * 0.5f;
            }
            std::string t = o.text ? o.text() : "";
            if (!t.empty()) {
                float tw = TextW(g_fSmall, sm, t.c_str(), sm * 0.04f), bw = tw + sm * 1.8f, x0 = xr - bw;
                Chamfer(dl, ImVec2(x0, y0), ImVec2(xr, y0 + bh), 6.f, IM_COL32(2, 2, 2, 235), Alpha(cGold, 0.8f), 1.3f);
                SpacedText(dl, g_fSmall, sm, ImVec2(x0 + sm * 0.9f, cy - sm * 0.58f), cGoldL, t.c_str(), sm * 0.04f);
            }
            break;
        }
        case OptType::Action: {   // a gold "seal" button
            const char* t = "EXECUTE";
            float tw = TextW(g_fHead, sm * 0.92f, t, 2.f), bw = tw + sm * 2.4f, bh = sm * 1.75f, x0 = x1 - bw, y0 = cy - bh * 0.5f;
            bool hot = ms.visible && ms.x >= x0 && ms.x <= x1 && ms.y >= y0 && ms.y <= y0 + bh;
            if (sel || hot) Chamfer(dl, ImVec2(x0, y0), ImVec2(x1, y0 + bh), 6.f, Mix(cGold, cGoldL, 0.3f * pulse), cWhite, 1.5f);
            else Chamfer(dl, ImVec2(x0, y0), ImVec2(x1, y0 + bh), 6.f, IM_COL32(5, 5, 5, 220), Alpha(cGold, 0.85f), 1.3f);
            SpacedText(dl, g_fHead, sm * 0.92f, ImVec2(x0 + (bw - tw) * 0.5f, cy - sm * 0.55f), (sel || hot) ? cBlack : cGold, t, 2.f);
            x1 = x0;
            break;
        }
        }
        if (o.needsRestart) {
            const char* rs = "RESTART";
            float lw = TextW(g_fBody, fs, o.label.c_str()), rw = TextW(g_fHead, sm * 0.72f, rs, 1.5f);
            float rx = pad + fs * 1.05f + lw + fs * 0.6f, rh = sm * 1.15f;
            Chamfer(dl, ImVec2(rx, cy - rh * 0.5f), ImVec2(rx + rw + 16, cy + rh * 0.5f), 4.f, IM_COL32(40, 6, 8, 200), Alpha(cCrimson, 0.95f), 1.3f);
            SpacedText(dl, g_fHead, sm * 0.72f, ImVec2(rx + 8, cy - sm * 0.4f), IM_COL32(240, 120, 110, 255), rs, 1.5f);
        }
    }
    dl->PopClipRect();
    if (items.empty()) dl->AddText(g_fBody, fs, ImVec2(pad, listTop), cDim, "(nothing on this page)");
    if (total > listH) {   // scroll bar: a thin gold line with a cyan grip
        float sx = W - pad + 4.f, h = listH, th = h * listH / total, ty = listTop + h * scroll / total;
        dl->AddRectFilled(ImVec2(sx - 0.75f, listTop), ImVec2(sx + 0.75f, listBottom), Alpha(cGoldD, 0.9f));
        Chamfer(dl, ImVec2(sx - 3.5f, ty), ImVec2(sx + 3.5f, ty + th), 2.5f, cGold, 0);
    }
    // soft fade at the list's top and bottom edges when it scrolls
    if (scroll > 0.5f) dl->AddRectFilledMultiColor(ImVec2(rx0, listTop - 2), ImVec2(rx1, listTop + rowH * 0.6f), IM_COL32(2, 2, 2, 200), IM_COL32(2, 2, 2, 200), 0, 0);
    if (scroll + listH < total - 0.5f) dl->AddRectFilledMultiColor(ImVec2(rx0, listBottom - rowH * 0.6f), ImVec2(rx1, listBottom + 2), 0, 0, IM_COL32(2, 2, 2, 200), IM_COL32(2, 2, 2, 200));

    // ---------------------------------------------------------------- info box (a scroll of parchment text) + key hints
    float hy = H - fs * 6.3f;
    {
        float bx0 = pad, bx1 = W - pad, by0 = hy, by1 = H - fs * 2.35f;
        Chamfer(dl, ImVec2(bx0, by0), ImVec2(bx1, by1), 10.f, IM_COL32(5, 5, 5, 200), Alpha(cGoldD, 0.95f), 1.3f);
        Chamfer(dl, ImVec2(bx0 + 4, by0 + 4), ImVec2(bx1 - 4, by1 - 4), 8.f, 0, Alpha(cGoldD, 0.45f), 1.f);
        float lw = TextW(g_fHead, sm * 0.8f, "CODEX", 2.f);
        Chamfer(dl, ImVec2(bx0 + sm, by0 - sm * 0.68f), ImVec2(bx0 + sm * 3.4f + lw, by0 + sm * 0.68f), 5.f, cGold, Alpha(cWhite, 0.8f), 1.2f);
        SpacedText(dl, g_fHead, sm * 0.8f, ImVec2(bx0 + sm * 2.2f, by0 - sm * 0.46f), cBlack, "CODEX", 2.f);
        if (!items.empty()) {
            const Option& o = opts[items[(std::min)(g_sel, (int)items.size() - 1)]];
            std::string h = o.help;
            if (!o.key.empty()) h += (h.empty() ? "" : "   ") + std::string("[") + o.key + "]";
            float tx0 = bx0 + sm * 1.0f, ty0 = by0 + sm * 1.0f, wrapW = (bx1 - sm * 1.0f) - tx0, availH = by1 - sm * 0.4f - ty0;
            float ts = sm;
            for (int it = 0; it < 8; it++) {
                float th = g_fSmall->CalcTextSizeA(ts, FLT_MAX, wrapW, h.c_str()).y;
                if (th <= availH || ts <= sm * 0.7f) break;
                ts = (std::max)(sm * 0.7f, ts * 0.93f);
            }
            dl->PushClipRect(ImVec2(bx0 + 2.f, by0 + 2.f), ImVec2(bx1 - 2.f, by1 - 2.f), true);
            dl->AddText(g_fSmall, ts, ImVec2(tx0, ty0), IM_COL32(226, 214, 186, 255), h.c_str(), nullptr, wrapW);
            dl->PopClipRect();
        }
    }
    {
        struct K { const char* key; const char* what; };
        bool hk = !items.empty() && opts[items[(std::min)(g_sel, (int)items.size() - 1)]].type == OptType::Hotkey;
        const K keysN[] = { { "A / ENTER", "CHANGE" }, { "Y / HOME", "UNDO" }, { "LB / RB", "TAB" }, { "B / BKSP", "CLOSE" }, { "MOUSE", "CLICK / WHEEL" } };
        const K keysHX[] = { { "A / ENTER / CLICK", "UNBIND KEY + PAD" }, { "RIGHT", "BACK TO KEYS" }, { "LB / RB", "TAB" }, { "B / BKSP", "CLOSE" } };
        const K keysH0[] = { { "A / ENTER / CLICK", "BIND" }, { "LEFT / CLICK X", "UNBIND" }, { "LB / RB", "TAB" }, { "B / BKSP", "CLOSE" } };
        const K keysHL[] = { { "A / ENTER / CLICK", "BIND" }, { "ALWAYS BOUND", "PANEL KEY" }, { "LB / RB", "TAB" }, { "B / BKSP", "CLOSE" } };
        bool lockedRow = hk && opts[items[(std::min)(g_sel, (int)items.size() - 1)]].noUnbind;
        const K* keysH = lockedRow ? keysHL : g_hkX ? keysHX : keysH0;
        const K keysC[] = { { "KEY", "KEYBOARD" }, { "PAD", "HOLD + RELEASE" }, { "BKSP", "CLEAR KEY" }, { "ESC", "CANCEL" } };
        const K* keys = g_capOpt >= 0 ? keysC : hk ? keysH : keysN;
        int nk = g_capOpt >= 0 ? 4 : hk ? 4 : 5;
        float ks = sm * 0.86f, tot = 0.f;
        for (int i = 0; i < nk; i++) { const K& k = keys[i]; tot += TextW(g_fHead, ks * 0.85f, k.key, 1.f) + ks * 1.3f + ks * 0.45f + TextW(g_fSmall, ks, k.what, ks * 0.05f) + ks * 1.4f; }
        float avail = W - 2.f * (pad + 20.f);
        if (tot > avail) { ks *= avail / tot; tot = avail; }
        float x = (W - tot) * 0.5f, ky = H - fs * 1.85f, kh = ks * 1.5f;
        for (int i = 0; i < nk; i++) {
            const K& k = keys[i];
            float kw = TextW(g_fHead, ks * 0.85f, k.key, 1.f) + ks * 1.3f, x0 = x;
            bool isClose = strcmp(k.what, "CLOSE") == 0;
            bool hot = isClose && ms.visible && ms.x >= x0 && ms.x <= x0 + kw + ks * 4.5f && ms.y >= ky && ms.y <= ky + kh;
            Chamfer(dl, ImVec2(x, ky), ImVec2(x + kw, ky + kh), 4.f, hot ? Alpha(cCrimson, 0.85f) : IM_COL32(8, 8, 8, 230), hot ? cGoldL : Alpha(cGold, 0.9f), 1.2f);
            SpacedText(dl, g_fHead, ks * 0.85f, ImVec2(x + ks * 0.65f, ky + (kh - ks * 0.85f) * 0.5f), hot ? cWhite : cGoldL, k.key, 1.f);
            x += kw + ks * 0.45f;
            x += SpacedText(dl, g_fSmall, ks, ImVec2(x, ky + (kh - ks) * 0.5f - 1), hot ? cWhite : cDim, k.what, ks * 0.05f) + ks * 1.4f;
            if (isClose) g_hits.push_back({ x0, ky, x - ks * 1.4f, ky + kh, 3, 0, 0, 0 });
        }
    }
    // ---------------------------------------------------------------- mouse pointer: a gold arrowhead with a cyan core
    // and a soft glow, larger than a desktop pointer so it reads at panel distance in the headset
    if (ms.alpha > 0.02f) {
        const float a = ms.alpha, s = fs * 1.55f;
        const ImVec2 t(ms.x, ms.y);
        const ImVec2 P[7] = { t, ImVec2(t.x, t.y + s), ImVec2(t.x + s * 0.27f, t.y + s * 0.76f), ImVec2(t.x + s * 0.47f, t.y + s * 1.12f),
                              ImVec2(t.x + s * 0.62f, t.y + s * 1.04f), ImVec2(t.x + s * 0.43f, t.y + s * 0.69f), ImVec2(t.x + s * 0.76f, t.y + s * 0.69f) };
        ImVec2 sh[7]; for (int k = 0; k < 7; k++) sh[k] = ImVec2(P[k].x + 3.f, P[k].y + 4.f);
        dl->AddConcavePolyFilled(sh, 7, IM_COL32(0, 0, 0, (int)(140 * a)));
        for (int g = 3; g >= 1; g--) dl->AddPolyline(P, 7, Alpha(IM_COL32(255, 196, 92, 255), 0.10f * a * (4 - g)), ImDrawFlags_Closed, 2.f + g * 3.f);
        dl->AddConcavePolyFilled(P, 7, Alpha(IM_COL32(7, 7, 7, 255), 0.95f * a));
        ImVec2 in[4] = { ImVec2(t.x + s * 0.08f, t.y + s * 0.22f), ImVec2(t.x + s * 0.08f, t.y + s * 0.78f), ImVec2(t.x + s * 0.24f, t.y + s * 0.62f), ImVec2(t.x + s * 0.5f, t.y + s * 0.62f) };
        dl->AddConvexPolyFilled(in, 4, Alpha(cGold, 0.30f * a));
        for (int k = 0; k < 7; k++) {   // rim: light gold at the tip -> deep gold at the tail
            const ImVec2& q0 = P[k]; const ImVec2& q1 = P[(k + 1) % 7];
            float u = ((q0.y + q1.y) * 0.5f - t.y) / (s * 1.12f);
            dl->AddLine(q0, q1, Alpha(Mix(cGoldL, cGoldD, u), a), 2.5f);
        }
        float pr = s * 0.12f * (0.85f + 0.15f * sinf(g_anim * 6.f));
        dl->AddCircleFilled(t, pr * 1.9f, Alpha(cGoldL, 0.25f * a), 16);
        Diamond(dl, t, pr * 0.9f, Alpha(cGoldL, a), Alpha(cWhite, a), 1.f);
        if (ms.left || ms.right) dl->AddCircle(t, s * 0.32f, Alpha(ms.left ? cGoldL : cGold, a), 24, 2.f);
    }
    ImGui::End();
    ImGui::Render();
}

bool IsOpen() { return g_open; }
void StartDump() {
    if (g_dump.active || Options::Get().Pages().empty()) return;
    g_dump = Dump{};
    g_dump.savedPage = g_page; g_dump.savedSel = g_sel; g_dump.savedOpen = g_open;
    g_capOpt = -1;
    if (!g_open) OpenNow();
    g_openAnim = 1.f;
    g_dump.active = true; g_page = 0; g_sel = 0; g_dump.t0 = NowS();
    Log("vrkit: panel dump started (%zu pages)", Options::Get().Pages().size());
}
bool DumpActive() { return g_dump.active; }
bool DumpShot(std::string* name) {
    if (!g_dump.active || !g_dump.ready) return false;
    auto pages = Options::Get().Pages();
    std::string pg = g_dump.page < (int)pages.size() ? pages[g_dump.page] : "page";
    for (auto& ch : pg) if (!isalnum((unsigned char)ch)) ch = '_';
    char buf[160];
    snprintf(buf, sizeof buf, "%02d_%s_%d", g_dump.page + 1, pg.c_str(), g_dump.shot + 1);
    if (name) *name = buf;
    g_dump.ready = false; g_dump.t0 = NowS();
    if (g_dump.lastOfPage) { ++g_dump.page; g_dump.shot = 0; } else ++g_dump.shot;
    g_page = (std::min)(g_dump.page, (int)pages.size() - 1); g_sel = 0;
    if (g_dump.page >= (int)pages.size()) {   // done: back to where the user was
        g_dump.active = false;
        g_page = g_dump.savedPage; g_sel = g_dump.savedSel;
        if (!g_dump.savedOpen) Close();
        Log("vrkit: panel dump finished");
    }
    return true;
}
void SetOpen(bool open) { if (open == g_open) return; if (open) OpenNow(); else Close(); }
bool IsCapturing() { return g_open && g_capOpt >= 0; }
void SetBackgroundAlpha(float a) { g_s.backgroundAlpha = a < 0.3f ? 0.3f : a > 1.f ? 1.f : a; }

} } } // namespace vrkit::menu::core
