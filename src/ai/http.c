#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#include <wincrypt.h>
#include "http.h"

static char *g_ca_path;
static HCERTSTORE g_ca_store;
static HCERTCHAINENGINE g_ca_engine;
static SRWLOCK g_ca_lock = SRWLOCK_INIT;

void http_init(const char *ca_bundle_path) {
    uw_free(g_ca_path);
    g_ca_path = ca_bundle_path ? uw_strdup(ca_bundle_path) : NULL;
}

/* Load the bundled Mozilla CA set (PEM) into an exclusive-root chain engine, once. */
static bool ca_engine(void) {
    AcquireSRWLockExclusive(&g_ca_lock);
    if (!g_ca_engine && g_ca_path) {
        void *data;
        size_t size;
        if (uw_read_file(g_ca_path, &data, &size)) {
            g_ca_store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, NULL);
            const char *p = (const char *)data, *end = p + size;
            int n = 0;
            while (p < end) {
                const char *b = strstr(p, "-----BEGIN CERTIFICATE-----");
                if (!b) break;
                const char *e = strstr(b, "-----END CERTIFICATE-----");
                if (!e) break;
                e += 25;
                DWORD der_len = 0;
                if (CryptStringToBinaryA(b, (DWORD)(e - b), CRYPT_STRING_BASE64HEADER, NULL, &der_len, NULL, NULL)) {
                    BYTE *der = (BYTE *)uw_alloc(der_len);
                    if (CryptStringToBinaryA(b, (DWORD)(e - b), CRYPT_STRING_BASE64HEADER, der, &der_len, NULL, NULL) &&
                        CertAddEncodedCertificateToStore(g_ca_store, X509_ASN_ENCODING, der, der_len, CERT_STORE_ADD_ALWAYS, NULL))
                        n++;
                    uw_free(der);
                }
                p = e;
            }
            uw_free(data);
            CERT_CHAIN_ENGINE_CONFIG cfg;
            memset(&cfg, 0, sizeof cfg);
            cfg.cbSize = sizeof cfg;
            cfg.hExclusiveRoot = g_ca_store;
            if (!CertCreateCertificateChainEngine(&cfg, &g_ca_engine)) g_ca_engine = NULL;
            UW_LOGI("http: bundled CA set loaded (%d roots)", n);
        }
    }
    bool ok = g_ca_engine != NULL;
    ReleaseSRWLockExclusive(&g_ca_lock);
    return ok;
}

static bool verify_with_bundle(PCCERT_CONTEXT cert, const wchar_t *host) {
    if (!ca_engine()) return false;
    CERT_CHAIN_PARA para;
    memset(&para, 0, sizeof para);
    para.cbSize = sizeof para;
    PCCERT_CHAIN_CONTEXT chain = NULL;
    if (!CertGetCertificateChain(g_ca_engine, cert, NULL, cert->hCertStore, &para, 0, NULL, &chain)) return false;
    bool ok = false;
    SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl;
    memset(&ssl, 0, sizeof ssl);
    ssl.cbSize = sizeof ssl;
    ssl.dwAuthType = AUTHTYPE_SERVER;
    ssl.pwszServerName = (wchar_t *)host;
    CERT_CHAIN_POLICY_PARA pp;
    memset(&pp, 0, sizeof pp);
    pp.cbSize = sizeof pp;
    pp.pvExtraPolicyPara = &ssl;
    /* revocation servers may be unreachable from isolated exhibition networks */
    pp.dwFlags = CERT_CHAIN_POLICY_IGNORE_ALL_REV_UNKNOWN_FLAGS;
    CERT_CHAIN_POLICY_STATUS ps;
    memset(&ps, 0, sizeof ps);
    ps.cbSize = sizeof ps;
    if (CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain, &pp, &ps)) ok = ps.dwError == 0;
    DWORD trust = chain->TrustStatus.dwErrorStatus & ~(DWORD)(CERT_TRUST_REVOCATION_STATUS_UNKNOWN | CERT_TRUST_IS_OFFLINE_REVOCATION);
    if (trust) ok = false;
    CertFreeCertificateChain(chain);
    return ok;
}

typedef struct VerifyCtx { const wchar_t *host; bool verified; bool failed; } VerifyCtx;

/* Called after the TLS handshake and before any request bytes (incl. the API key) are sent. */
static void CALLBACK status_cb(HINTERNET h, DWORD_PTR ctx, DWORD status, LPVOID info, DWORD len) {
    UW_UNUSED(info); UW_UNUSED(len);
    VerifyCtx *v = (VerifyCtx *)ctx;
    if (!v || status != WINHTTP_CALLBACK_STATUS_SENDING_REQUEST) return;
    PCCERT_CONTEXT cert = NULL;
    DWORD sz = sizeof cert;
    if (WinHttpQueryOption(h, WINHTTP_OPTION_SERVER_CERT_CONTEXT, &cert, &sz) && cert) {
        v->verified = verify_with_bundle(cert, v->host);
        CertFreeCertificateContext(cert);
    }
    if (!v->verified) { v->failed = true; WinHttpCloseHandle(h); }
}

void http_cancel(HttpCancel *c) {
    if (!c) return;
    InterlockedExchange(&c->flag, 1);
    if (c->lock) AcquireSRWLockExclusive((PSRWLOCK)&c->lock);
    if (c->handle) { WinHttpCloseHandle((HINTERNET)c->handle); c->handle = NULL; }
    if (c->lock) ReleaseSRWLockExclusive((PSRWLOCK)&c->lock);
}

static void set_handle(HttpCancel *c, HINTERNET h) {
    if (!c) return;
    AcquireSRWLockExclusive((PSRWLOCK)&c->lock);
    c->handle = h;
    ReleaseSRWLockExclusive((PSRWLOCK)&c->lock);
}

static const char *winhttp_err(DWORD e) {
    switch (e) {
    case ERROR_WINHTTP_TIMEOUT: return "连接超时";
    case ERROR_WINHTTP_NAME_NOT_RESOLVED: return "无法解析服务器地址 (请检查网络或 Base URL)";
    case ERROR_WINHTTP_CANNOT_CONNECT: return "无法连接到服务器 (网络不通或被防火墙拦截)";
    case ERROR_WINHTTP_CONNECTION_ERROR: return "连接被中断";
    case ERROR_WINHTTP_SECURE_FAILURE: return "HTTPS 安全连接失败 (证书无效)";
    case ERROR_WINHTTP_OPERATION_CANCELLED: return "已取消";
    case ERROR_WINHTTP_INVALID_URL: return "URL 格式无效";
    default: return "网络错误";
    }
}

static void proxy_from_env(wchar_t *out, size_t n) {
    out[0] = 0;
    wchar_t v[512];
    DWORD k = GetEnvironmentVariableW(L"HTTPS_PROXY", v, 512);
    if (!k) k = GetEnvironmentVariableW(L"https_proxy", v, 512);
    if (!k || k >= 512) return;
    const wchar_t *p = v;
    if (!wcsncmp(p, L"http://", 7)) p += 7;
    swprintf(out, n, L"%s", p);
    size_t L = wcslen(out);
    if (L && out[L - 1] == L'/') out[L - 1] = 0;
}

static bool attempt(const HttpReq *r, HttpResult *res, bool fallback) {
    wchar_t *wurl = uw_utf8_to_wide(r->url);
    URL_COMPONENTS uc;
    memset(&uc, 0, sizeof uc);
    uc.dwStructSize = sizeof uc;
    wchar_t host[256], path[2048];
    uc.lpszHostName = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;
    wchar_t extra[1024];
    uc.lpszExtraInfo = extra;
    uc.dwExtraInfoLength = 1024;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) { snprintf(res->err, sizeof res->err, "URL 格式无效: %s", r->url); uw_free(wurl); return false; }
    uw_free(wurl);
    if (uc.dwExtraInfoLength) wcsncat(path, extra, 2047 - wcslen(path));

    wchar_t proxy[512] = { 0 };
    if (r->proxy && r->proxy[0]) {
        wchar_t *wp = uw_utf8_to_wide(r->proxy);
        const wchar_t *p = wp;
        if (!wcsncmp(p, L"http://", 7)) p += 7;
        swprintf(proxy, 512, L"%s", p);
        uw_free(wp);
    } else {
        proxy_from_env(proxy, 512);
    }
    HINTERNET ses = proxy[0] ? WinHttpOpen(L"UltraWallStudio/0.1", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy, WINHTTP_NO_PROXY_BYPASS, 0)
                             : WinHttpOpen(L"UltraWallStudio/0.1", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!ses) { snprintf(res->err, sizeof res->err, "无法初始化网络"); return false; }
    /* Windows 10 21H2 needs TLS 1.2 enabled explicitly for WinHTTP */
    DWORD protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2 | 0x00002000 /* TLS1_3 */;
    if (!WinHttpSetOption(ses, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos)) {
        protos = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(ses, WINHTTP_OPTION_SECURE_PROTOCOLS, &protos, sizeof protos);
    }
    int to = r->timeout_ms > 0 ? r->timeout_ms : 120000;
    WinHttpSetTimeouts(ses, 15000, 15000, 30000, to);
    HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
    bool ok = false;
    HINTERNET req = NULL;
    VerifyCtx vctx = { host, false, false };
    if (con) {
        wchar_t *wm = uw_utf8_to_wide(r->method ? r->method : "GET");
        req = WinHttpOpenRequest(con, wm, path, NULL, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                 uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
        uw_free(wm);
    }
    if (req) {
        set_handle(r->cancel, req);
        if (fallback) {
            DWORD fl = SECURITY_FLAG_IGNORE_UNKNOWN_CA;
            WinHttpSetOption(req, WINHTTP_OPTION_SECURITY_FLAGS, &fl, sizeof fl);
            WinHttpSetOption(req, WINHTTP_OPTION_CONTEXT_VALUE, &(DWORD_PTR){ (DWORD_PTR)&vctx }, sizeof(DWORD_PTR));
            WinHttpSetStatusCallback(req, status_cb, WINHTTP_CALLBACK_FLAG_SEND_REQUEST, 0);
        }
        wchar_t *wh = r->headers ? uw_utf8_to_wide(r->headers) : NULL;
        BOOL sent = WinHttpSendRequest(req, wh ? wh : WINHTTP_NO_ADDITIONAL_HEADERS, wh ? (DWORD)-1L : 0, (LPVOID)r->body,
                                       (DWORD)r->body_len, (DWORD)r->body_len, fallback ? (DWORD_PTR)&vctx : 0);
        uw_free(wh);
        if (sent && WinHttpReceiveResponse(req, NULL)) {
            DWORD code = 0, sz = sizeof code;
            WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, NULL, &code, &sz, NULL);
            res->status = (int)code;
            char buf[16384];
            for (;;) {
                if (r->cancel && r->cancel->flag) break;
                DWORD got = 0;
                if (!WinHttpReadData(req, buf, sizeof buf, &got)) {
                    DWORD e = GetLastError();
                    if (!(r->cancel && r->cancel->flag)) snprintf(res->err, sizeof res->err, "%s", winhttp_err(e));
                    break;
                }
                if (!got) { ok = true; break; }
                if (r->on_data) r->on_data(r->user, buf, got);
            }
        } else {
            DWORD e = GetLastError();
            if (vctx.failed) snprintf(res->err, sizeof res->err, "服务器证书无法验证，已阻止发送 API Key");
            else if (!(r->cancel && r->cancel->flag)) snprintf(res->err, sizeof res->err, "%s (错误 %lu)", winhttp_err(e), e);
            if (e == ERROR_WINHTTP_SECURE_FAILURE && !fallback) res->status = -1;   /* signal: retry with bundled CAs */
        }
        set_handle(r->cancel, NULL);
        if (!vctx.failed) WinHttpCloseHandle(req);
    } else if (!res->err[0]) {
        snprintf(res->err, sizeof res->err, "无法连接到服务器");
    }
    if (con) WinHttpCloseHandle(con);
    WinHttpCloseHandle(ses);
    if (r->cancel && r->cancel->flag) snprintf(res->err, sizeof res->err, "已取消");
    return ok;
}

bool http_request(const HttpReq *r, HttpResult *res) {
    memset(res, 0, sizeof *res);
    bool ok = attempt(r, res, false);
    if (!ok && res->status == -1 && !(r->cancel && r->cancel->flag)) {
        /* old Windows root store (e.g. unpatched LTSC): verify against the bundled CA set instead */
        UW_LOGW("http: system certificate validation failed, retrying with the bundled CA set");
        memset(res, 0, sizeof *res);
        ok = attempt(r, res, true);
        res->used_ca_fallback = true;
    }
    return ok;
}
