/* tools/fuzz/audio_slow.c — slow-bit-path build of src/bink_audio.c.
 *
 * The fuzzer binary links the normal audio decoder (fast bit readers) and this
 * copy side by side. This copy renames its exported symbols and maps the two
 * inlined fast helpers back to the slow functions, so the fuzz modes can feed
 * the same bytes to both paths and compare the results byte for byte.
 */

#include "audio_slow.h"
#include "bink_bitstream.h"
#include "bink_rdft.h"
#include "bink_rdft_orig.h"
#include "bink_log.h"
#include "bink_memory.h"

#define bink_audio_init bink_audio_init_slow
#define bink_audio_reserve bink_audio_reserve_slow
#define bink_audio_fuzz_coeffs bink_audio_fuzz_coeffs_slow
#define bink_audio_decode bink_audio_decode_slow
#define bink_audio_free bink_audio_free_slow
#define bink_audio_get_block_size bink_audio_get_block_size_slow
#define bink_audio_get_output bink_audio_get_output_slow
#define bink_audio_init_legacy bink_audio_init_legacy_slow
#define bink_audio_decode_legacy bink_audio_decode_legacy_slow
#define bink_audio_close_legacy bink_audio_close_legacy_slow

#define bink_bs_read_bits_fast bink_bs_read_bits
#define bink_bs_read_bit_fast bink_bs_read_bit

#include "../../src/bink_audio.c"
