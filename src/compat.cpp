#include "compat.h"

#include <windows.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "log.h"

namespace compat {
namespace {
struct Rec { std::string what; bool found; int variant; bool layoutBad; };
std::vector<Rec> g_recs;
std::mutex g_m;
char g_sum[128] = "no hooks yet";
std::string g_details;
void Rebuild() {
    int found = 0, fb = 0, bad = 0;
    g_details.clear();
    for (auto& r : g_recs) {
        found += r.found && !r.layoutBad;
        fb += r.found && r.variant > 0;
        bad += r.layoutBad;
        g_details += r.what + ": " + (!r.found ? "NOT FOUND (feature off)" : r.layoutBad ? "found, data layout changed (feature off)"
                                                  : r.variant ? "found (fallback signature)" : "found") + "\n";
    }
    snprintf(g_sum, sizeof(g_sum), "%d / %zu engine hooks%s%s", found, g_recs.size(), fb ? ", some by fallback" : "",
             bad ? ", layout check failed" : "");
}
}  // namespace

void Note(const char* what, bool found, int variant) {
    if (!what) return;
    std::lock_guard<std::mutex> l(g_m);
    for (auto& r : g_recs)
        if (r.what == what) { r.found = found; r.variant = variant; Rebuild(); return; }
    g_recs.push_back({what, found, variant, false});
    Rebuild();
    LOG("compat: %s %s", what, found ? (variant ? "found by fallback signature" : "found") : "NOT FOUND - this feature is off for this game version");
}
void LayoutProblem(const char* what) {
    std::lock_guard<std::mutex> l(g_m);
    for (auto& r : g_recs)
        if (r.what == what) { r.layoutBad = true; Rebuild(); break; }
    LOG("compat: %s - the game's data no longer looks as expected (game update?): feature switched off, the game runs unmodified there", what);
}
const char* Summary() { std::lock_guard<std::mutex> l(g_m); static char b[128]; memcpy(b, g_sum, sizeof(b)); return b; }
const char* Details() { std::lock_guard<std::mutex> l(g_m); static std::string d; d = g_details; return d.c_str(); }
}  // namespace compat
