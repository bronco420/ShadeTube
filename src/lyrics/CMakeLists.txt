add_library(st_lyrics STATIC
    Lyrics.cpp Lyrics.h
    LocalLyrics.cpp
    Translate.cpp Translate.h
    LyricsSync.cpp LyricsSync.h
    LrclibPublish.cpp LrclibPublish.h
    LyricSearch.cpp LyricSearch.h
    SongFacts.cpp SongFacts.h
    Romanize.cpp Romanize.h
    WordSources.cpp WordSources.h
)
# shell32 / propsys / ole32: System.Music.Lyrics of non-MP3 local files (Windows property system).
# elscore: offline language detection of lyrics (Extended Linguistic Services), for the translation.
# windowsapp: C++/WinRT, Windows.Globalization.JapanesePhoneticAnalyzer (kanji readings for the romanization).
# Linux has none of the three (gated: sidecar .lrc / ID3 lyrics, a script-based language guess, kana-only Japanese).
target_link_libraries(st_lyrics PUBLIC st_core)
if(WIN32)
    if(ST_XP)
        # Windows XP: no property system (propsys) and no Extended Linguistic Services (elscore, Windows 7+); the
        # XP readers in SongFacts / Romanize take the other paths. shell32 / ole32 are XP's own.
        target_link_libraries(st_lyrics PRIVATE shell32 ole32)
    else()
        target_link_libraries(st_lyrics PRIVATE shell32 propsys ole32 elscore windowsapp)
    endif()
endif()
