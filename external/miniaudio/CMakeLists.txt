# miniaudio 0.11.26 by David Reid, vendored unchanged from https://github.com/mackron/miniaudio (miniaudio.h and its
# two-line miniaudio.c, tag 0.11.26). Public domain or MIT-0: see LICENSE. The audio output on Linux
# (src/audio/MiniaudioOutput): PulseAudio (PipeWire's pulse server too), ALSA, and the null backend for tests. The
# backends' libraries are loaded at run time (dlopen), so nothing links against libpulse / libasound. Android: AAudio
# (API 26+; libaaudio.so, loaded at run time too).
add_library(miniaudio STATIC miniaudio.c miniaudio.h)
target_include_directories(miniaudio SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32 AND ST_XP)
    # Windows XP: DirectSound (one shared mixer, from Windows 98) and WinMM's waveOut / waveIn, both runtime-linked (no
    # dsound.lib / winmm.lib import). No WASAPI, which is Vista+.
    target_compile_definitions(miniaudio PUBLIC
        MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL MA_ENABLE_DSOUND MA_ENABLE_WINMM
        MA_NO_DECODING MA_NO_ENCODING MA_NO_GENERATION MA_NO_RESOURCE_MANAGER MA_NO_NODE_GRAPH MA_NO_ENGINE)
    find_package(Threads REQUIRED)
    target_link_libraries(miniaudio PUBLIC Threads::Threads ole32 uuid)
else()
    target_compile_definitions(miniaudio PUBLIC
        MA_ENABLE_ONLY_SPECIFIC_BACKENDS MA_ENABLE_NULL
        $<IF:$<BOOL:${APPLE}>,MA_ENABLE_COREAUDIO,$<IF:$<BOOL:${ANDROID}>,MA_ENABLE_AAUDIO,MA_ENABLE_PULSEAUDIO$<SEMICOLON>MA_ENABLE_ALSA>>
        MA_NO_DECODING MA_NO_ENCODING MA_NO_GENERATION MA_NO_RESOURCE_MANAGER MA_NO_NODE_GRAPH MA_NO_ENGINE)
    find_package(Threads REQUIRED)
    target_link_libraries(miniaudio PUBLIC ${CMAKE_DL_LIBS} Threads::Threads m)
endif()
if(APPLE)
    # macOS: CoreAudio (miniaudio's runtime linking off, the frameworks linked directly).
    target_compile_definitions(miniaudio PUBLIC MA_NO_RUNTIME_LINKING)
    target_link_libraries(miniaudio PUBLIC "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
endif()
set_target_properties(miniaudio PROPERTIES POSITION_INDEPENDENT_CODE ON)
