#include <arm_neon.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* GRAY16 -> GRAY8 normalization kernels: accuracy and speed. */

/* Q8 factor, vmull_u16 */
static void kern_q8 (const uint16_t *in, uint8_t *out, size_t n, uint16_t lo, uint16_t hi)
{
  const uint32_t range = (uint32_t) (hi - lo);
  const uint16_t scale = (uint16_t) (((255u << 8) + (range >> 1)) / range);
  const uint16x8_t vmin = vdupq_n_u16 (lo), vrange = vdupq_n_u16 ((uint16_t) range);
  const uint16x4_t vscale = vdup_n_u16 (scale);
  const uint32x4_t vround = vdupq_n_u32 (128u);
  for (size_t x = 0; x + 8 <= n; x += 8) {
    uint16x8_t t = vminq_u16 (vqsubq_u16 (vld1q_u16 (in + x), vmin), vrange);
    uint32x4_t l = vaddq_u32 (vmull_u16 (vget_low_u16 (t), vscale), vround);
    uint32x4_t h = vaddq_u32 (vmull_u16 (vget_high_u16 (t), vscale), vround);
    vst1_u8 (out + x, vqmovn_u16 (vcombine_u16 (vshrn_n_u32 (l, 8), vshrn_n_u32 (h, 8))));
  }
}

/* Q16 factor, widen + 32-bit multiply-accumulate */
static void kern_q16 (const uint16_t *in, uint8_t *out, size_t n, uint16_t lo, uint16_t hi)
{
  const uint32_t range = (uint32_t) (hi - lo);
  const uint32_t scale = ((255u << 16) + (range >> 1)) / range;
  const uint16x8_t vmin = vdupq_n_u16 (lo), vrange = vdupq_n_u16 ((uint16_t) range);
  const uint32x4_t vscale = vdupq_n_u32 (scale), vround = vdupq_n_u32 (1u << 15);
  for (size_t x = 0; x + 8 <= n; x += 8) {
    uint16x8_t t = vminq_u16 (vqsubq_u16 (vld1q_u16 (in + x), vmin), vrange);
    uint32x4_t l = vmlaq_u32 (vround, vmovl_u16 (vget_low_u16 (t)), vscale);
    uint32x4_t h = vmlaq_u32 (vround, vmovl_u16 (vget_high_u16 (t)), vscale);
    vst1_u8 (out + x, vqmovn_u16 (vcombine_u16 (vshrn_n_u32 (l, 16), vshrn_n_u32 (h, 16))));
  }
}

/* Normalized 16-bit factor (2^15 <= scale < 2^16), vmull_u16 and a
 * rounding shift by s */
static void kern_norm16 (const uint16_t *in, uint8_t *out, size_t n, uint16_t lo, uint16_t hi)
{
  const uint32_t range = (uint32_t) (hi - lo);
  int s = 0;
  while ((((uint64_t) 255 << (s + 1)) + (range >> 1)) / range < 65536u) s++;
  const uint16_t scale = (uint16_t) ((((uint64_t) 255 << s) + (range >> 1)) / range);
  const uint16x8_t vmin = vdupq_n_u16 (lo), vrange = vdupq_n_u16 ((uint16_t) range);
  const uint16x4_t vscale = vdup_n_u16 (scale);
  const int32x4_t vshift = vdupq_n_s32 (-s);
  for (size_t x = 0; x + 8 <= n; x += 8) {
    uint16x8_t t = vminq_u16 (vqsubq_u16 (vld1q_u16 (in + x), vmin), vrange);
    uint32x4_t l = vrshlq_u32 (vmull_u16 (vget_low_u16 (t), vscale), vshift);
    uint32x4_t h = vrshlq_u32 (vmull_u16 (vget_high_u16 (t), vscale), vshift);
    vst1_u8 (out + x, vqmovn_u16 (vcombine_u16 (vqmovn_u32 (l), vqmovn_u32 (h))));
  }
}

static uint8_t ref (uint16_t v, uint16_t lo, uint16_t hi)
{
  if (v <= lo) return 0;
  if (v >= hi) return 255;
  return (uint8_t) (((uint64_t) (v - lo) * 255 * 2 + (hi - lo)) / (2 * (uint64_t) (hi - lo)));
}

typedef void (*kern_fn) (const uint16_t *, uint8_t *, size_t, uint16_t, uint16_t);

static double now_ms (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

int main (int argc, char **argv)
{
  const size_t w = 1920, h = 1080, n = w * h;
  const int iters = argc > 1 ? atoi (argv[1]) : 200;
  uint16_t *in = aligned_alloc (64, n * 2);
  uint8_t *out = aligned_alloc (64, n);
  uint32_t seed = 1;
  for (size_t i = 0; i < n; i++) {
    seed = seed * 1664525u + 1013904223u;
    in[i] = (uint16_t) (12345 + (seed >> 8) % (54321 - 12345 + 1));
  }
  const struct { const char *name; kern_fn fn; } k[] = {
    {"q8 vmull", kern_q8}, {"q16 vmla", kern_q16},
    {"norm16 vmull+vrshl", kern_norm16},
  };
  /* accuracy over all inputs and several ranges */
  static uint16_t all[65536];
  static uint8_t o[65536];
  for (int i = 0; i < 65536; i++) all[i] = (uint16_t) i;
  const uint16_t ranges[][2] = {{0, 1}, {0, 255}, {1000, 1300}, {1000, 20000},
    {0, 40000}, {12345, 54321}, {0, 65535}};
  for (int j = 0; j < 3; j++) {
    int maxerr = 0;
    for (size_t r = 0; r < sizeof (ranges) / sizeof (ranges[0]); r++) {
      k[j].fn (all, o, 65536, ranges[r][0], ranges[r][1]);
      for (int i = 0; i < 65536; i++) {
        int d = abs ((int) o[i] - ref ((uint16_t) i, ranges[r][0], ranges[r][1]));
        if (d > maxerr) maxerr = d;
      }
    }
    printf ("%-22s max error vs exact: %d\n", k[j].name, maxerr);
  }
  /* speed: 1920x1080 frame, interleaved rounds, best of 5 */
  double best[3] = {1e9, 1e9, 1e9};
  unsigned sum = 0;
  for (int round = 0; round < 5; round++)
    for (int j = 0; j < 3; j++) {
      double t0 = now_ms ();
      for (int it = 0; it < iters; it++) {
        k[j].fn (in, out, n, 12345, 54321);
        sum += out[it % n];
      }
      double ms = (now_ms () - t0) / iters;
      if (ms < best[j]) best[j] = ms;
    }
  for (int j = 0; j < 3; j++)
    printf ("%-22s %.3f ms/frame (1920x1080, best of 5 x %d)\n", k[j].name, best[j], iters);
  printf ("checksum %u\n", sum);
  free (in);
  free (out);
  return 0;
}
