#pragma once
// Zoom Meeting SDK headers. The Windows SDK has shipped two layouts (flat h/ and
// h/meeting_service_components + h/rawdata); support both.
#include "platform.h"
#if defined(ZSN_WIN) && !defined(WIN32)
#define WIN32
#endif
#if defined(ZSN_WIN)
#include <windows.h>   // the SDK headers expect Windows types to be defined first
#endif

#include <zoom_sdk.h>
#include <zoom_sdk_def.h>
#include <auth_service_interface.h>
#include <meeting_service_interface.h>
#include <setting_service_interface.h>

#if __has_include(<meeting_service_components/meeting_recording_interface.h>)
#include <meeting_service_components/meeting_recording_interface.h>
#else
#include <meeting_recording_interface.h>
#endif
#if __has_include(<meeting_service_components/meeting_configuration_interface.h>)
#include <meeting_service_components/meeting_configuration_interface.h>
#endif
#if __has_include(<meeting_service_components/meeting_audio_interface.h>)
#include <meeting_service_components/meeting_audio_interface.h>   // 7.2.x participants header uses AudioType without including it
#endif
#if __has_include(<meeting_service_components/meeting_chat_interface.h>)
#include <meeting_service_components/meeting_chat_interface.h>
#else
#include <meeting_chat_interface.h>
#endif
#if __has_include(<meeting_service_components/meeting_participants_ctrl_interface.h>)
#include <meeting_service_components/meeting_participants_ctrl_interface.h>
#else
#include <meeting_participants_ctrl_interface.h>
#endif
#if __has_include(<rawdata/zoom_rawdata_api.h>)
#include <rawdata/zoom_rawdata_api.h>
#else
#include <zoom_rawdata_api.h>
#endif
#if __has_include(<rawdata/rawdata_renderer_interface.h>)
#include <rawdata/rawdata_renderer_interface.h>
#else
#include <rawdata_renderer_interface.h>
#endif
#if __has_include(<rawdata/rawdata_audio_helper_interface.h>)
#include <rawdata/rawdata_audio_helper_interface.h>
#else
#include <rawdata_audio_helper_interface.h>
#endif
#if __has_include(<zoom_sdk_raw_data_def.h>)
#include <zoom_sdk_raw_data_def.h>
#else
#include <rawdata_def.h>
#endif
