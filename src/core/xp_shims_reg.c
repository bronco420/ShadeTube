#define _WIN32_WINNT 0x0501
#define WINVER 0x0501
#include <winsock2.h>
#include <windows.h>
#include <string.h>

/* Vista+ registry helpers, rebuilt on the XP-era API so the binary imports nothing ADVAPI32 does not export.
 * The value-type filter (RRF_RT_*) is part of the contract callers rely on: they use it to ask "is this a REG_SZ?"
 * without reading untyped data, so the shim answers the same ERROR_UNSUPPORTED_TYPE for a mismatched type. */
/* mingw winreg.h defines only some of the RRF_RT_* names: one guard each. */
#ifndef RRF_RT_REG_NONE
#define RRF_RT_REG_NONE 0x00000001
#endif
#ifndef RRF_RT_REG_SZ
#define RRF_RT_REG_SZ 0x00000002
#endif
#ifndef RRF_RT_REG_EXPAND_SZ
#define RRF_RT_REG_EXPAND_SZ 0x00000004
#endif
#ifndef RRF_RT_REG_BINARY
#define RRF_RT_REG_BINARY 0x00000008
#endif
#ifndef RRF_RT_REG_DWORD
#define RRF_RT_REG_DWORD 0x00000010
#endif
#ifndef RRF_RT_REG_DWORD_BIG_ENDIAN
#define RRF_RT_REG_DWORD_BIG_ENDIAN 0x00000020
#endif
#ifndef RRF_RT_REG_LINK
#define RRF_RT_REG_LINK 0x00000040
#endif
#ifndef RRF_RT_REG_MULTI_SZ
#define RRF_RT_REG_MULTI_SZ 0x00000080
#endif
#ifndef RRF_RT_REG_RESOURCE_LIST
#define RRF_RT_REG_RESOURCE_LIST 0x00000100
#endif
#ifndef RRF_RT_REG_FULL_RESOURCE_DESCRIPTOR
#define RRF_RT_REG_FULL_RESOURCE_DESCRIPTOR 0x00000200
#endif
#ifndef RRF_RT_REG_RESOURCE_REQUIREMENTS_LIST
#define RRF_RT_REG_RESOURCE_REQUIREMENTS_LIST 0x00000400
#endif
#ifndef RRF_RT_REG_QWORD
#define RRF_RT_REG_QWORD 0x00000800
#endif
#ifndef RRF_ZEROONFAILURE
#define RRF_ZEROONFAILURE 0x00000002
#endif

static BOOL rrf_type_allowed(DWORD flags, DWORD type) {
    const DWORD mask = flags & 0x00000FFF;
    if (!mask) return TRUE;   /* no type restriction */
    switch (type) {
    case REG_NONE: return (mask & RRF_RT_REG_NONE) != 0;
    case REG_SZ: return (mask & RRF_RT_REG_SZ) != 0;
    case REG_EXPAND_SZ: return (mask & RRF_RT_REG_EXPAND_SZ) != 0;
    case REG_BINARY: return (mask & RRF_RT_REG_BINARY) != 0;
    case REG_DWORD: return (mask & RRF_RT_REG_DWORD) != 0;
    case REG_DWORD_BIG_ENDIAN: return (mask & RRF_RT_REG_DWORD_BIG_ENDIAN) != 0;
    case REG_LINK: return (mask & RRF_RT_REG_LINK) != 0;
    case REG_MULTI_SZ: return (mask & RRF_RT_REG_MULTI_SZ) != 0;
    case REG_RESOURCE_LIST: return (mask & RRF_RT_REG_RESOURCE_LIST) != 0;
    case REG_FULL_RESOURCE_DESCRIPTOR: return (mask & RRF_RT_REG_FULL_RESOURCE_DESCRIPTOR) != 0;
    case REG_RESOURCE_REQUIREMENTS_LIST: return (mask & RRF_RT_REG_RESOURCE_REQUIREMENTS_LIST) != 0;
    case REG_QWORD: return (mask & RRF_RT_REG_QWORD) != 0;
    default: return FALSE;
    }
}

LSTATUS WINAPI xp_RegGetValueW(HKEY key, LPCWSTR subKey, LPCWSTR value, DWORD flags, LPDWORD type, PVOID data,
                               LPDWORD cbData) {
    HKEY hk = key;
    HKEY opened = NULL;
    LSTATUS st;
    DWORD t = 0;
    DWORD need = 0;

    if (!cbData) return ERROR_INVALID_PARAMETER;
    if (data && (flags & RRF_ZEROONFAILURE)) memset(data, 0, *cbData);

    if (subKey) {
        st = RegOpenKeyExW(key, subKey, 0, KEY_QUERY_VALUE, &opened);
        if (st != ERROR_SUCCESS) return st;
        hk = opened;
    }

    st = RegQueryValueExW(hk, value, NULL, &t, NULL, &need);
    if (st != ERROR_SUCCESS) {
        if (opened) RegCloseKey(opened);
        return st;
    }
    if (!rrf_type_allowed(flags, t)) {
        if (opened) RegCloseKey(opened);
        return ERROR_UNSUPPORTED_TYPE;
    }
    if (type) *type = t;
    if (!data) {   /* size query */
        *cbData = need;
        if (opened) RegCloseKey(opened);
        return ERROR_SUCCESS;
    }
    if (*cbData < need) {
        *cbData = need;
        if (opened) RegCloseKey(opened);
        return ERROR_MORE_DATA;
    }

    st = RegQueryValueExW(hk, value, NULL, &t, (LPBYTE)data, &need);
    if (st == ERROR_SUCCESS) *cbData = need;
    else if (flags & RRF_ZEROONFAILURE)
        memset(data, 0, *cbData);
    if (opened) RegCloseKey(opened);
    return st;
}

LSTATUS WINAPI xp_RegSetKeyValueW(HKEY key, LPCWSTR subKey, LPCWSTR value, DWORD type, LPCVOID data, DWORD cbData) {
    HKEY hk = key;
    HKEY opened = NULL;
    LSTATUS st = ERROR_SUCCESS;

    if (subKey) {
        /* RegSetKeyValueW creates the subkey on demand, so mirror that instead of failing on a missing one. */
        st = RegCreateKeyExW(key, subKey, 0, NULL, 0, KEY_SET_VALUE, NULL, &opened, NULL);
        if (st != ERROR_SUCCESS) return st;
        hk = opened;
    }
    st = RegSetValueExW(hk, value, 0, type, (const BYTE*)data, cbData);
    if (opened) RegCloseKey(opened);
    return st;
}

LSTATUS WINAPI xp_RegDeleteKeyValueW(HKEY key, LPCWSTR subKey, LPCWSTR value) {
    HKEY hk = key;
    HKEY opened = NULL;
    LSTATUS st = ERROR_SUCCESS;

    if (subKey) {
        st = RegOpenKeyExW(key, subKey, 0, KEY_SET_VALUE, &opened);
        if (st != ERROR_SUCCESS) return st;
        hk = opened;
    }
    st = RegDeleteValueW(hk, value);
    if (opened) RegCloseKey(opened);
    return st;
}

LSTATUS WINAPI xp_RegDeleteTreeW(HKEY key, LPCWSTR subKey) {
    HKEY hk = key;
    HKEY opened = NULL;
    LSTATUS st = ERROR_SUCCESS;
    DWORD index = 0;
    wchar_t name[256];
    DWORD nameLen;
    DWORD values;

    if (subKey) {
        st = RegOpenKeyExW(key, subKey, 0, KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE | KEY_SET_VALUE, &opened);
        if (st != ERROR_SUCCESS) return st;
        hk = opened;
    }

    /* Depth first: a key can only be removed once it has no children, which is what RegDeleteTreeW guarantees. */
    for (;;) {
        nameLen = (DWORD)(sizeof name / sizeof name[0]);
        st = RegEnumKeyExW(hk, index, name, &nameLen, NULL, NULL, NULL, NULL);
        if (st == ERROR_NO_MORE_ITEMS) break;
        if (st != ERROR_SUCCESS) goto done;
        st = xp_RegDeleteTreeW(hk, name);
        if (st != ERROR_SUCCESS) goto done;
    }

    values = 0;
    for (;;) {
        nameLen = (DWORD)(sizeof name / sizeof name[0]);
        st = RegEnumValueW(hk, 0, name, &nameLen, NULL, NULL, NULL, NULL);
        if (st == ERROR_NO_MORE_ITEMS) break;
        if (st != ERROR_SUCCESS) goto done;
        st = RegDeleteValueW(hk, name);
        if (st != ERROR_SUCCESS) goto done;
        values++;
    }

    st = ERROR_SUCCESS;
done:
    if (opened) RegCloseKey(opened);
    return st;
}
