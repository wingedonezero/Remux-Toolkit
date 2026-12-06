// The correlate task of rtk-gpu: how alike two pieces of audio are, and how
// far apart in time, for many pairs at once. The renamer's Correlation mode
// (src/tools/video_renamer): port of the per-pair maths of
// python/remux_toolkit/tools/video_renamer/matchers/audio/correlation.py
// (compare_templates), which does it with scipy on the CPU.
//
// For each pair of equally long pieces r and t (32-bit float samples):
//
//   r, t    each made zero-mean and of unit spread: (x - mean) / (std + 1e-9)
//   c       their full cross-correlation (every lag from -(L-1) to L-1)
//   k       where |c| is largest
//   score   |c[k]| / (sqrt(sum(r^2) * sum(t^2)) + 1e-9): 1 for identical
//           sound, near 0 for unrelated sound
//   lag     k as a lag in samples: r[n] is like t[n - lag]
//
//   rtk-gpu correlate-session
//
// The worker says {"type":"reply","ready":true,"device":"cuda"} when torch
// is up ("cpu" when there is no usable GPU: slower, the same numbers). Each
// line on its standard input is then one request:
//
//   {"pairs": 20, "length": 720000, "ref": "<path>", "tgt": "<path>"}
//
// ref and tgt are paths (files, or shared memory blocks) each holding
// pairs * length samples, piece after piece. The answer:
//
//   {"type":"reply","scores":[...],"lags":[...]}     one of each per pair
//
// The session ends when the input ends.

#ifndef RTK_GPU_CORRELATE_H
#define RTK_GPU_CORRELATE_H

namespace rtk::gpu {

// Returns the worker's exit code; throws on a bad request or a torch failure.
int task_correlate_session();

} // namespace rtk::gpu

#endif
