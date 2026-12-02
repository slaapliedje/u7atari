// Debug builds: the script step "speech N" (platform/common/script.c) starts speech track N as the
// usecode's StartSpeech intrinsic does, so the main game's speech path can be tested without
// waiting for the story to call for it.
#include "u7port.h"
#include "plat.h"
#include "voice.h"
#include "preload.h"
#include "itemcmd.h"
#include "itemovr2.h"
#include "easyfile.h"
#include "debug.h"

extern "C" void debug_play_speech(int16_t track)
{
	if ((int8_t) SpeechPlayer.selectTrack(track))
		SpeechPlayer.playFile(SpeechFileName, track);
	else
		plat_log("speech: no such track\r\n");
}

// The script step "npcs NAME": every NPC written to GAMEDAT/NAME as NPC.DAT holds them (count,
// extra count, then each record and what it carries), by the game's own SaveNpcs, which nothing
// else calls: a played game's NPCs for the Jaguar engine.
extern "C" void debug_save_npcs(const char *name)
{
	char file[80];

	snprintf(file, sizeof file, "%s", name);
	SaveNpcs(BuildPath(GamedatPath, file, 0));
}
