#pragma once
#include <recomp_audio_psx.h>
#if !defined(RECOMP_AUDIO_PSX_HAS_FAST_RESUME)
#error "The shared audio core must provide the fast-resume API (rap_config.fast_resume_ms); update its pin"
#endif
#define rab_config rap_config
#define rab_stats rap_stats
#define rab_bridge rap_bridge
#define rab_config_defaults rap_config_defaults
#define rab_init rap_init
#define rab_free rap_free
#define rab_resume_after_sink rap_resume_after_sink
#define rab_push rap_push
#define rab_pull rap_pull
#define rab_fill_ms rap_fill_ms
#define rab_get_stats rap_get_stats
