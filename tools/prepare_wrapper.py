"""Adapt the MIT Open MPC VST2 wrapper to bit-exact float passthrough."""

from pathlib import Path
import sys


source = Path(sys.argv[1]).read_text()
start = "\n#ifdef PLUG_EFFECT\nstatic int16_t f2s"
end = "\n#else\nstatic void run_block(AEffect *e, float **out"
if source.count(start) != 1 or source.count(end) != 1:
    raise SystemExit("Open MPC wrapper changed. Check the Groove passthrough anchors.")
lo, hi = source.index(start), source.index(end)
source = source[:lo] + """
#ifdef PLUG_EFFECT
static void run_block(AEffect *e, float **in, float **out, int32_t n, int accumulate) {
    flush_pend0(e);
    housekeeping(e, n);
    for (int32_t i = 0; i < n; ++i) {
        float left = in && in[0] ? in[0][i] : 0.0f;
        float right = in && in[1] ? in[1][i] : 0.0f;
        if (accumulate) {
            out[0][i] += left;
            out[1][i] += right;
        } else {
            memcpy(&out[0][i], &left, sizeof left);
            memcpy(&out[1][i], &right, sizeof right);
        }
    }
}

static void processReplacing(AEffect *e, float **in, float **out, int32_t n) { run_block(e, in, out, n, 0); }
static void process(AEffect *e, float **in, float **out, int32_t n) { run_block(e, in, out, n, 1); }
""" + source[hi:]

# The shipping Linux wrapper finds the module in /proc/self/maps. Host tests
# on macOS need the same sibling-data behaviour using dladdr instead.
header = '#include "plugin_dir.h"'
if source.count(header) != 1:
    raise SystemExit("Open MPC wrapper changed. Check the Groove module path anchor.")
source = source.replace(header, """
#ifdef __APPLE__
#include <dlfcn.h>
static int mpc_plugin_dir(char *path, size_t size) {
    Dl_info info;
    if (!dladdr((const void *)&mpc_plugin_dir, &info) || !info.dli_fname) return 0;
    const char *slash = strrchr(info.dli_fname, '/');
    size_t length = slash ? (size_t)(slash - info.dli_fname) : 0;
    if (!length || length >= size) return 0;
    memcpy(path, info.dli_fname, length);
    path[length] = 0;
    return 1;
}
#else
#include "plugin_dir.h"
#endif
""".strip())
Path(sys.argv[2]).write_text(source)
