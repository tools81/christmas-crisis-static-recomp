/* Update check at start-up.

   Asks the GitHub API for the latest release of APP_REPO_OWNER/APP_REPO_NAME.
   If its tag (vX.Y.Z) is newer than APP_VERSION, the player is asked whether
   to update; the release's .zip is downloaded, and a small PowerShell helper
   waits for this process to exit, unpacks the zip over the program folder
   (saves\ and the .ini are never in the zip, so they are kept) and starts
   the game again.

   A private repository needs a token: update_token= in the .ini or the
   XMASCRISIS_GH_TOKEN environment variable.  Any failure (offline, no
   release, rate limit) is logged and the game starts normally.  Disable
   with update_check=0 in the .ini or --no-update. */
#include "runtime.h"
#include "version.h"
#include "game_config.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")

/* GET https://<host><path>; returns a malloc'd body (NUL terminated).
   With location != NULL redirects are not followed: a redirect's target is
   copied there (2048 wide chars) and NULL is returned. */
static char *http_get(const wchar_t *host, const wchar_t *path, const char *token, const wchar_t *accept,
                      size_t *out_len, wchar_t *location) {
    char *body = NULL;
    size_t len = 0;
    HINTERNET ses = WinHttpOpen(L"ChristmasCrisisRecomp/" APP_VERSION_W, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) return NULL;
    WinHttpSetTimeouts(ses, 4000, 4000, 4000, 15000);
    HINTERNET con = WinHttpConnect(ses, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path, NULL, WINHTTP_NO_REFERER,
                                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE) : NULL;
    if (req) {
        DWORD redir = location ? WINHTTP_OPTION_REDIRECT_POLICY_NEVER : WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof redir);
        wchar_t hdr[512];
        int n = swprintf(hdr, 512, L"Accept: %ls\r\nX-GitHub-Api-Version: 2022-11-28\r\n", accept);
        if (token && *token) n += swprintf(hdr + n, 512 - n, L"Authorization: Bearer %hs\r\n", token);
        if (WinHttpSendRequest(req, hdr, (DWORD)-1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
            WinHttpReceiveResponse(req, NULL)) {
            DWORD status = 0, sz = sizeof status;
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &status, &sz, NULL);
            if (location && status >= 300 && status < 400) {
                DWORD lsz = 2048 * sizeof(wchar_t);
                location[0] = 0;
                WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, location, &lsz,
                                    WINHTTP_NO_HEADER_INDEX);
            } else if (status == 200) {
                for (;;) {
                    DWORD avail = 0, got = 0;
                    if (!WinHttpQueryDataAvailable(req, &avail) || !avail) break;
                    char *nb = (char *)realloc(body, len + avail + 1);
                    if (!nb) { free(body); body = NULL; break; }
                    body = nb;
                    if (!WinHttpReadData(req, body + len, avail, &got)) break;
                    len += got;
                }
                if (body) body[len] = 0;
            } else LOG("update: %ls%ls returned HTTP %lu", host, path, status);
        }
        WinHttpCloseHandle(req);
    }
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    if (out_len) *out_len = len;
    return body;
}

/* the string value of "key": "..." starting at p (no escapes in our values) */
static int json_str(const char *p, const char *key, char *out, size_t n) {
    char pat[64];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *k = strstr(p, pat);
    if (!k) return -1;
    k = strchr(k + strlen(pat), ':');
    if (!k) return -1;
    k = strchr(k, '"');
    if (!k) return -1;
    k++;
    const char *e = strchr(k, '"');
    if (!e || (size_t)(e - k) >= n) return -1;
    memcpy(out, k, (size_t)(e - k));
    out[e - k] = 0;
    return 0;
}

static void parse_ver(const char *s, int v[3]) {
    v[0] = v[1] = v[2] = 0;
    while (*s && (*s < '0' || *s > '9')) s++;
    sscanf(s, "%d.%d.%d", &v[0], &v[1], &v[2]);
}

int g_update_test;     /* --update-test: pretend to be 0.0.0, download only, install nothing */

static int newer(const char *tag) {
    int a[3], b[3];
    parse_ver(tag, a);
    parse_ver(g_update_test ? "0.0.0" : APP_VERSION, b);
    for (int i = 0; i < 3; i++) if (a[i] != b[i]) return a[i] > b[i];
    return 0;
}

int check_for_update(const char *token) {
    wchar_t path[256];
    swprintf(path, 256, L"/repos/%hs/%hs/releases/latest", APP_REPO_OWNER, APP_REPO_NAME);
    char *js = http_get(L"api.github.com", path, token, L"application/vnd.github+json", NULL, NULL);
    if (!js) { LOG("update: no release information (offline, or a private repository without a token)"); return 0; }
    char tag[64];
    if (json_str(js, "tag_name", tag, sizeof tag) || !newer(tag)) {
        LOG("update: up to date (%s)", APP_VERSION);
        free(js);
        return 0;
    }
    /* the release's zip asset: its API url downloads with the token too */
    char api_url[512] = "", name[256] = "";
    const char *assets = strstr(js, "\"assets\"");
    for (const char *p = assets; p && !api_url[0]; ) {
        const char *u = strstr(p, "\"url\"");
        if (!u) break;
        char url[512], nm[256];
        /* an asset object starts with its API url (.../releases/assets/<id>)
           followed by its name; other "url" keys (the uploader) are skipped */
        if (json_str(u, "url", url, sizeof url) == 0 && strstr(url, "/releases/assets/") &&
            json_str(u, "name", nm, sizeof nm) == 0) {
            size_t L = strlen(nm);
            if (L > 4 && !_stricmp(nm + L - 4, ".zip")) { strcpy(api_url, url); strcpy(name, nm); }
        }
        p = u + 5;
    }
    free(js);
    if (!api_url[0]) { LOG("update: release %s has no .zip", tag); return 0; }
    char msg[256];
    snprintf(msg, sizeof msg, "%s %s is available (you have %s).\n\nDownload and install it now?",
             GAME_TITLE, tag, APP_VERSION);
    if (!g_update_test && MessageBoxA(NULL, msg, GAME_TITLE " update", MB_YESNO | MB_ICONQUESTION) != IDYES) return 0;

    const char *host_s = strstr(api_url, "://");
    if (!host_s) return 0;
    host_s += 3;
    const char *path_s = strchr(host_s, '/');
    if (!path_s) return 0;
    wchar_t whost[128], wpath[512];
    swprintf(whost, 128, L"%.*hs", (int)(path_s - host_s), host_s);
    swprintf(wpath, 512, L"%hs", path_s);
    /* the asset URL redirects to a download host that must not receive the
       GitHub token: follow the redirect without it */
    size_t zlen = 0;
    static wchar_t loc[2048];
    loc[0] = 0;
    char *zip = http_get(whost, wpath, token, L"application/octet-stream", &zlen, loc);
    if (!zip && loc[0]) {
        URL_COMPONENTS uc;
        wchar_t h2[256], p2[2048], x2[2048];
        memset(&uc, 0, sizeof uc);
        uc.dwStructSize = sizeof uc;
        uc.lpszHostName = h2; uc.dwHostNameLength = 256;
        uc.lpszUrlPath = p2; uc.dwUrlPathLength = 2048;
        uc.lpszExtraInfo = x2; uc.dwExtraInfoLength = 2048;
        if (WinHttpCrackUrl(loc, 0, 0, &uc)) {
            static wchar_t full[4096];
            swprintf(full, 4096, L"%ls%ls", p2, x2);
            zip = http_get(h2, full, NULL, L"application/octet-stream", &zlen, NULL);
        }
    }
    if (g_update_test) {
        LOG("update test: release %s asset %s downloaded, %zu bytes", tag, name, zip ? zlen : 0);
        free(zip);
        return zip ? 1 : 0;
    }
    if (!zip || zlen < 1024) {
        free(zip);
        MessageBoxA(NULL, "The update could not be downloaded. The game will start normally.", GAME_TITLE, MB_ICONWARNING);
        return 0;
    }
    char tmp[MAX_PATH], zpath[MAX_PATH + 64], ps1[MAX_PATH + 64];
    GetTempPathA(sizeof tmp, tmp);
    snprintf(zpath, sizeof zpath, "%s%s", tmp, name);
    snprintf(ps1, sizeof ps1, "%sxmascrisis_update.ps1", tmp);
    FILE *f = fopen(zpath, "wb");
    if (!f) { free(zip); return 0; }
    fwrite(zip, 1, zlen, f);
    fclose(f);
    free(zip);
    f = fopen(ps1, "w");
    if (!f) return 0;
    /* wait for the game to exit, unpack (the zip has one top folder or the
       files at its root), copy over the program folder, restart */
    fputs("param([int]$ProcId, [string]$Zip, [string]$Dest, [string]$Exe)\n"
          "try { Wait-Process -Id $ProcId -Timeout 30 -ErrorAction SilentlyContinue } catch {}\n"
          "$t = Join-Path $env:TEMP ('ccupd_' + [guid]::NewGuid())\n"
          "Expand-Archive -LiteralPath $Zip -DestinationPath $t -Force\n"
          "$src = $t\n"
          "$top = Get-ChildItem $t\n"
          "if ($top.Count -eq 1 -and $top[0].PSIsContainer) { $src = $top[0].FullName }\n"
          "Get-ChildItem $src | Where-Object { $_.Name -ne 'saves' -and $_.Name -notlike '*.ini' } |"
          " ForEach-Object { Copy-Item $_.FullName -Destination $Dest -Recurse -Force }\n"
          "Remove-Item $t -Recurse -Force -ErrorAction SilentlyContinue\n"
          "Remove-Item $Zip -Force -ErrorAction SilentlyContinue\n"
          "Start-Process -FilePath (Join-Path $Dest $Exe) -WorkingDirectory $Dest\n", f);
    fclose(f);
    char exe[MAX_PATH], cmd[4096];
    GetModuleFileNameA(NULL, exe, sizeof exe);
    const char *base = strrchr(exe, '\\');
    base = base ? base + 1 : exe;
    snprintf(cmd, sizeof cmd,
             "powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"%s\" -ProcId %lu "
             "-Zip \"%s\" -Dest \"%s\" -Exe \"%s\"",
             ps1, GetCurrentProcessId(), zpath, host_exe_dir(), base);
    STARTUPINFOA si = {sizeof si};
    PROCESS_INFORMATION pi;
    if (CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        LOG("update: installing %s, restarting", tag);
        exit(0);
    }
    LOG("update: could not start the installer helper");
    return 0;
}
#else
int check_for_update(const char *token) { (void)token; return 0; }
#endif
