/* hqspeech: the game's spoken lines taken from a speech pack (a zip of WAV recordings, or the
 * folder it was unpacked into, as "U7 HQ Speech.zip": 01_Matched/SPC_07_..., INTRO_...,
 * ENDGAME_VOC1_...), each lined up with the game's own line and made at the rate it is wanted. */
#ifndef HQSPEECH_H
#define HQSPEECH_H

#include <filesystem>
#include <string>
#include <vector>

namespace hq {

/* the pack at p opened (false, and why, if it is not one) */
bool open(const std::filesystem::path &p, std::string &why);
bool active();

/* The pack's recording whose path holds where (and also, when given), played backwards if asked,
 * lined up with orig (the game's own line, its samples in -1..1 at orig_rate) and made at
 * out_rate for as long as orig lasts, as loud as orig. Empty when the pack has no such
 * recording or it does not match the game's line. */
std::vector<float> line(const char *where, const char *also, bool backwards, const std::vector<float> &orig,
	double orig_rate, double out_rate);

}

#endif
