# Native functions in BioShock Classic

The addresses below belong to the two projects' rebased images. BioShock 2
registers 24 renderer entry points in `tools/build_android.py`. The table
uses the implementation names from `android/render10/r10_engine_bs2.c`
without the common `void_bs2_` prefix.

| BioShock 2 entry points | Classic implementation and scope |
|---|---|
| `10C91DF0 find_16` | `109AF500 find16` uses Classic's carry in the hash, 24-byte entries and the value at offset 20. |
| `10D11AA0 memcmp` | `1094F200 memcmp_rhi` preserves the stopping pointers, sign, flag operands and loop count. |
| `10A3D550 guid_bits`, `10C90000 guid_number`, `10C970D0 guid_flag` | `10981300 guid_bits`, `109A8390 guid_number`, `10983110 guid_flag` write Classic's 128-bit key. |
| `10C90A90 guid_post4`, `10C90B80 guid_post5` | `109B5680 guid_post5` implements the five-bit case. No independent four-bit entry has been verified. |
| `10C98510 matrix_view`, `10C91300 matrix_screen`, `10C90C90 matrix_pixel` | Classic uses `10981900 matrix_product` and `109A5090 matrix_copy` for repeated matrix work. The original higher-level constant setters remain in place. |
| `10CCE4B0 commit_state`, `10CE70B0 replay_state`, `10C90300 material_words`, `10CD4560 copy_record` | Classic-specific operations are `1099FB30 render_state`, `10979870 compare_fields` and `109798D0 compare_records`. The build verifies the 31-slot jump table before using its ordinals. Full state commit and replay still use the Classic implementation. |
| `10C85D90 bindings_new`, `10C839E0 bindings_reset`, `10C84C40 bindings_free`, `10CCE0B0 set_texture`, `10C95590 shader_texture` | The layout, sampler and lifetime assumptions in these methods are specific to BioShock 2. Classic retains its resource and texture management. |
| `10C855C0 copy_pixel_shader`, `10C85580 copy_vertex_shader` | Classic retains its shader ownership and reference-count operations. |
| `112A6970 draw_indexed`, `10CD1D80 set_streams`, `10CC3A60 forget_declaration` | Classic keeps its draw and stream paths. The donor's declaration cache and COM ownership bookkeeping require its own object layouts. |

The donor's performance runs combined multiple changes. These included
renderer draw caching, loop skips and prefetching. Its `--state-locals` pass
is a separate compiler optimization. The Classic version is opt-in with
`--x87-locals` and keeps the shared backedge counter visible to waiting
threads.

## Other work in the frame and load paths

| Component | Classic entries |
|---|---|
| gameswf | `10BF3BA0` hashes keys. `10BF9DE0` and `10BFC280` search 28- and 52-byte slots. The 28-byte case corresponds to BioShock 2's `10D7C850`. Unusual locale and collision cases revert to the original. |
| Glyph atlas | At `10C19307` in `10C19300`, skip failed candidate positions as in BioShock 2's `10DA49A7`. The original checks the selected point, slides the glyph and maintains the lists. `10C19E44` ends the batch. |
| FMOD | `10E9A54A` implements Layer III sample dequantization, corresponding to BioShock 2's `10FED2C8`. Classic has different tables, structure offsets and unsigned comparisons. Unsupported granules stay on the original decoder. |
| MSVCR80 | Both direct and imported calls use `10014FB0 memcpy`, `10015320 memmove`, `10014A20 memset`, `100158E6 memcmp`, `100144D0 strlen`. The first three already had import replacements. The CRT path follows the cdecl contract, including caller-saved scratch registers. |

## Verification

`android/host/bs1_native_leaves.h` enumerates 11 renderer entries, three
gameswf entries and one FMOD entry. The build reroutes both direct calls and
the dispatch table, retaining the original symbols and branch profiles.
The build receipt records each route count, including the dispatch entry.
The CRT and atlas hooks are separate. No generated game code needs editing.

Run the host checks with the pinned generated inputs present.

```powershell
python -B -m unittest tests.test_native_routes tests.test_bs1_rhi tests.test_flash_lookup tests.test_crt_native tests.test_fmod_mp3 tests.test_state_locals
```

In a private QA profile, put the following lines in `perf-flags.env` and
restart the game to compare native plans with reference outputs. The
comparison keeps the reference result. Check the game log for
`[bs1-rhi]`, `[flash]`, `[atlas]` and `[native-mp3]`. Counts are logged
periodically. The first discrepancies are logged immediately.

```text
BIOSHOCK_RHI_NATIVE=2
BIOSHOCK_FLASH_LOOKUP=2
BIOSHOCK_ATLAS_PACKER=2
BIOSHOCK_FMOD_NATIVE=2
```

Each switch also accepts 0 for the original path and 1 for the default
native path. The CRT switch `BIOSHOCK_NATIVE_CRT` supports 0 and 1.
Remove the QA overrides before measuring performance. Comparison mode
does extra work and can change timings considerably.

The host renderer fixture compares the visible registers, flags, XMM
registers, loop counter and guest memory outside the released stack frame.
It reads the dispatch targets from the input image. Test cases include
overlapping matrices, the 64-bit shift boundary, unaligned comparisons,
all 31 state slots and pending handoffs.
