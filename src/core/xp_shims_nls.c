/* Vista+ NLS (national language support), stubbed onto the Windows XP / 2000 API: CompareStringW, LCMapStringW,
 * GetLocaleInfoW, GetDateFormatW, GetTimeFormatW all take an LCID there, the Ex forms a locale name. A bare language
 * subtag is mapped to that language's default LCID when it is not the machine's own language; the machine's language
 * keeps the user's locale, so regional formats (dates, numbers) stay right. Declared in XpCompat.h, which #defines
 * the Vista+ names onto these. */
#define _WIN32_WINNT 0x0501
#define WINVER 0x0501
#include <windows.h>
#include <wchar.h>

/* Flags Windows Vista and later added, folded onto what CompareStringW / LCMapStringW understand. */
#ifndef LINGUISTIC_IGNORECASE
#define LINGUISTIC_IGNORECASE 0x00000010
#endif
#ifndef LINGUISTIC_IGNOREDIACRITIC
#define LINGUISTIC_IGNOREDIACRITIC 0x00000020
#endif
#ifndef SORT_DIGITSASNUMBERS
#define SORT_DIGITSASNUMBERS 0x00000008
#endif
/* Vista+ and not in XP's winnls.h: the flag itself is meaningless here (a string with an embedded NUL compares up to
 * it anyway), and LOCALE_SMONTHDAY is answered by the "d MMMM" XpCompat.h documents. */
#ifndef NORM_STOP_ON_NULL
#define NORM_STOP_ON_NULL 0x10000000
#endif
#ifndef LOCALE_SMONTHDAY
#define LOCALE_SMONTHDAY 0x00000078
#endif

static LCID lcid_of(LPCWSTR name) {
    const LCID user = GetUserDefaultLCID();
    if (!name || !*name) return name ? LOCALE_INVARIANT : user;   /* "" = invariant, NULL = the user's */
    if (!_wcsicmp(name, L"!x-sys-default-locale")) return LOCALE_SYSTEM_DEFAULT;
    struct Entry {
        const wchar_t* tag;
        LANGID lang;
    };
    static const struct Entry kLangs[] = {
        {L"tr", LANG_TURKISH},   {L"en", LANG_ENGLISH},  {L"de", LANG_GERMAN},     {L"es", LANG_SPANISH},
        {L"fr", LANG_FRENCH},    {L"id", LANG_INDONESIAN}, {L"ja", LANG_JAPANESE}, {L"ko", LANG_KOREAN},
        {L"pt", LANG_PORTUGUESE}, {L"ru", LANG_RUSSIAN}, {L"uk", LANG_UKRAINIAN},  {L"zh", LANG_CHINESE},
        {L"it", LANG_ITALIAN},   {L"nl", LANG_DUTCH},    {L"pl", LANG_POLISH},     {L"ar", LANG_ARABIC},
    };
    for (size_t i = 0; i < sizeof kLangs / sizeof kLangs[0]; ++i) {
        const size_t n = wcslen(kLangs[i].tag);
        if (_wcsnicmp(name, kLangs[i].tag, n) != 0) continue;
        if (name[n] != L'\0' && name[n] != L'-' && name[n] != L'_') continue;
        if (PRIMARYLANGID(MAKELANGID(kLangs[i].lang, SUBLANG_NEUTRAL)) == PRIMARYLANGID(LANGIDFROMLCID(user)))
            return user;
        return MAKELCID(MAKELANGID(kLangs[i].lang, SUBLANG_DEFAULT), SORT_DEFAULT);
    }
    return user;
}

int WINAPI xp_CompareStringEx(LPCWSTR locale, DWORD flags, LPCWCH s1, int c1, LPCWCH s2, int c2, void* version,
                              void* reserved, LPARAM param) {
    (void)version;
    (void)reserved;
    (void)param;
    DWORD f = 0;
    if (flags & (NORM_IGNORECASE | LINGUISTIC_IGNORECASE)) f |= NORM_IGNORECASE;
    if (flags & (NORM_IGNORENONSPACE | LINGUISTIC_IGNOREDIACRITIC)) f |= NORM_IGNORENONSPACE;
    if (flags & NORM_IGNORESYMBOLS) f |= NORM_IGNORESYMBOLS;
    if (flags & NORM_IGNOREKANATYPE) f |= NORM_IGNOREKANATYPE;
    if (flags & NORM_IGNOREWIDTH) f |= NORM_IGNOREWIDTH;
    if (flags & NORM_STOP_ON_NULL) f |= NORM_STOP_ON_NULL;
    /* SORT_DIGITSASNUMBERS has no XP equivalent: the strings still compare, just not numerically. */
    return CompareStringW(lcid_of(locale), f, s1, c1, s2, c2);
}

int WINAPI xp_LCMapStringEx(LPCWSTR locale, DWORD flags, LPCWCH src, int cchSrc, LPWSTR dst, int cchDst, void* version,
                               void* reserved, LPARAM param) {
    (void)version;
    (void)reserved;
    (void)param;
    return LCMapStringW(lcid_of(locale), flags, src, cchSrc, dst, cchDst);
}

int WINAPI xp_GetLocaleInfoEx(LPCWSTR locale, LCTYPE type, LPWSTR buf, int cch) {
    if (type == LOCALE_SMONTHDAY) {
        /* Vista+ only, and the value it reports for every language the app ships is "d MMMM" (it, en, de, es, fr, pt,
         * ru...); the East Asian ones put the month first. GetLocaleInfoW has no such LCTYPE, so answer it here. */
        static const wchar_t kMonthDay[] = L"d MMMM";
        const int n = (int)(sizeof kMonthDay / sizeof kMonthDay[0]);
        if (cch < n) {
            if (buf && cch > 0) buf[0] = L'\0';
            return 0;
        }
        wmemcpy(buf, kMonthDay, (size_t)n);
        return n;
    }
    return GetLocaleInfoW(lcid_of(locale), type, buf, cch);
}

int WINAPI xp_GetDateFormatEx(LPCWSTR locale, DWORD flags, const SYSTEMTIME* time, LPCWSTR format, LPWSTR buf, int cch,
                                 LPCWSTR calendar) {
    (void)calendar;
    return GetDateFormatW(lcid_of(locale), flags, time, format, buf, cch);
}

int WINAPI xp_GetTimeFormatEx(LPCWSTR locale, DWORD flags, const SYSTEMTIME* time, LPCWSTR format, LPWSTR buf, int cch) {
    return GetTimeFormatW(lcid_of(locale), flags, time, format, buf, cch);
}

int WINAPI xp_GetNumberFormatEx(LPCWSTR locale, DWORD flags, LPCWSTR value, const void* format, LPWSTR buf, int cch) {
    (void)format;
    return GetNumberFormatW(lcid_of(locale), flags, value, NULL, buf, cch);
}

/* The user's UI language list (Vista+), which on XP is the one language chosen in the Regional Options dialog: its
 * ISO 639 code ("it", "pt", "de"...) from GetUserDefaultUILanguage, as a MUI-style double-terminated list. i18n only
 * looks at the part of each name before "-", so the bare code is enough. */
BOOL WINAPI xp_GetUserPreferredUILanguages(DWORD flags, PULONG numLanguages, PWSTR languagesBuffer,
                                           PULONG bufferSize) {
    (void)flags;
    wchar_t tag[16] = L"en";
    const int len = GetLocaleInfoW(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT),
                                   LOCALE_SISO639LANGNAME | LOCALE_NOUSEROVERRIDE, tag, 16);
    if (len > 0) tag[len - 1] = L'\0';
    const size_t need = wcslen(tag) + 2;   /* the name, its NUL and the list's closing NUL */
    if (!bufferSize) return FALSE;
    if (!languagesBuffer) {   /* size query */
        *bufferSize = (ULONG)need;
        if (numLanguages) *numLanguages = 0;
        return TRUE;
    }
    if (*bufferSize < need) {
        *bufferSize = (ULONG)need;
        return FALSE;
    }
    wmemcpy(languagesBuffer, tag, wcslen(tag));
    languagesBuffer[wcslen(tag)] = L'\0';
    languagesBuffer[wcslen(tag) + 1] = L'\0';
    *bufferSize = (ULONG)need;
    if (numLanguages) *numLanguages = 1;
    return TRUE;
}

