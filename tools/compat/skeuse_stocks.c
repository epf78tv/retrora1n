#define NP_NAME   "skeuse_stocks"
#define NP_CLASS  "SkeuSEStocksProtocol"
#include "skeuse_netproto.h"

#define OFF_PATH   "/private/var/tmp/skeuse_no_stocks"
#define YF         "https://query1.finance.yahoo.com"
#define MAX_SYMS   64
#define MAX_POINTS 2000

static CFStringRef S_HOST, S_PATH;

static int sfmt(char *out, size_t cap, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    int k = R.vsnp(out, cap, fmt, ap);
    va_end(ap);
    if (k < 0 || (size_t)k >= cap) { out[0] = 0; return 0; }
    return 1;
}

static void xml_unescape(char *s) {
    static const struct { const char *e; char c; } ent[] = {
        { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' }, { "&quot;", '"' }, { "&apos;", '\'' },
    };
    char *w = s;
    for (char *r = s; *r;) {
        unsigned i;
        for (i = 0; i < sizeof ent / sizeof *ent; i++) {
            size_t n = strlen(ent[i].e);
            if (!strncmp(r, ent[i].e, n)) { *w++ = ent[i].c; r += n; break; }
        }
        if (i == sizeof ent / sizeof *ent) *w++ = *r++;
    }
    *w = 0;
}

static int next_elem(const char **pos, const char *tag, char *out, size_t cap) {
    char open[32], close[32];
    if (!sfmt(open, sizeof open, "<%s>", tag) ||
        !sfmt(close, sizeof close, "</%s>", tag)) return 0;
    const char *a = strstr(*pos, open);
    if (!a) return 0;
    a += strlen(open);
    const char *b = strstr(a, close);
    if (!b || (size_t)(b - a) >= cap) return 0;
    memcpy(out, a, (size_t)(b - a));
    out[b - a] = 0;
    xml_unescape(out);
    *pos = b + strlen(close);
    return 1;
}

static int query_type(const char *in, char *out, size_t cap) {
    const char *q = strstr(in, "<query "), *gt = q ? strchr(q, '>') : NULL, *t = q ? strstr(q, " type=\"") : NULL;
    if (!t || t > gt) return 0;
    t += 7;
    const char *e = strchr(t, '"');
    if (!e || (size_t)(e - t) >= cap) return 0;
    memcpy(out, t, (size_t)(e - t));
    out[e - t] = 0;
    return 1;
}

static int sym_ok(const char *s) {
    size_t n = strlen(s);
    if (!n || n > 24) return 0;
    for (; *s; s++)
        if (!((*s >= 'A' && *s <= 'Z') || (*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') ||
              *s == '^' || *s == '.' || *s == '-' || *s == '=' || *s == '_')) return 0;
    return 1;
}

static const void *chart_result(CFTypeRef j) { return jidx(jget(jget(j, "chart"), "result"), 0); }

static void put_num(buf_t *o, const char *tag, const void *n, const char *fmt) {
    double v;
    if (!jnum(n, &v)) return;
    bput(o, "<%s>", tag);
    bput(o, fmt, v);
    bput(o, "</%s>", tag);
}
static void put_str(buf_t *o, const char *tag, const void *s) {
    char t[512];
    if (!jstr(s, t, sizeof t) || !t[0]) return;
    bput(o, "<%s>", tag);
    bput_xml(o, t);
    bput(o, "</%s>", tag);
}

static int first_num(const void *a, double *v) {
    for (CFIndex i = 0; i < jcount(a); i++) if (jnum(jidx(a, i), v)) return 1;
    return 0;
}

static int quote_one(const char *sym, buf_t *o) {
    char es[96], url[256];
    url_escape(sym, es, sizeof es);
    if (!sfmt(url, sizeof url, YF "/v8/finance/chart/%s?range=1d&interval=1d", es)) return 0;
    CFTypeRef j = fetch_json(url, 1);
    const void *r = chart_result(j), *m = jget(r, "meta");
    double price, prev, ph = 2, v;
    int ok = m && jnum(jget(m, "regularMarketPrice"), &price);
    if (ok) {
        if (!jnum(jget(m, "previousClose"), &prev) && !jnum(jget(m, "chartPreviousClose"), &prev)) prev = price;
        jnum(jget(m, "priceHint"), &ph);
        int d = ph < 0 ? 0 : ph > 6 ? 6 : (int)ph;
        bput(o, "<quote><symbol>");
        bput_xml(o, sym);
        bput(o, "</symbol>");
        if (jget(m, "longName")) put_str(o, "name", jget(m, "longName")); else put_str(o, "name", jget(m, "shortName"));
        put_str(o, "sname", jget(m, "shortName"));
        put_str(o, "exchange", jget(m, "fullExchangeName"));
        bput(o, "<price>%.*f</price><change>%+.*f</change>", d, price, d, price - prev);
        const void *q = jidx(jget(jget(r, "indicators"), "quote"), 0);
        if (first_num(jget(q, "open"), &v)) bput(o, "<open>%.*f</open>", d, v);
        if (jnum(jget(m, "regularMarketDayHigh"), &v)) bput(o, "<high>%.*f</high>", d, v);
        if (jnum(jget(m, "regularMarketDayLow"), &v)) bput(o, "<low>%.*f</low>", d, v);
        put_num(o, "volume", jget(m, "regularMarketVolume"), "%.0f");
        double lo, hi;
        if (jnum(jget(m, "fiftyTwoWeekLow"), &lo) && jnum(jget(m, "fiftyTwoWeekHigh"), &hi))
            bput(o, "<yearrange>%.*f - %.*f</yearrange>", d, lo, d, hi);
        bput(o, "<link>https://finance.yahoo.com/quote/%s</link></quote>", es);
    }
    if (j) CFRelease(j);
    return ok;
}

static int do_quotes(const char *in, buf_t *o) {
    const char *p = strstr(in, "<list>");
    if (!p) return 0;
    char sym[64];
    int asked = 0, got = 0;
    bput(o, "<response><result type=\"getquotes\"><list>");
    while (asked < MAX_SYMS && next_elem(&p, "symbol", sym, sizeof sym)) {
        if (!sym_ok(sym)) continue;
        asked++;
        got += quote_one(sym, o);
    }
    bput(o, "</list></result></response>");
    return got || !asked;
}

static int do_symbol(const char *in, buf_t *o) {
    char phrase[128], cnt[16], ep[400], url[600];
    const char *p = in;
    if (!next_elem(&p, "phrase", phrase, sizeof phrase) || !phrase[0]) return 0;
    long want = 10;
    p = in;
    if (next_elem(&p, "count", cnt, sizeof cnt)) want = R.strtol_(cnt, NULL, 10);
    if (want < 1 || want > 25) want = 10;
    url_escape(phrase, ep, sizeof ep);
    if (!sfmt(url, sizeof url, YF "/v1/finance/search?q=%s&quotesCount=%ld&newsCount=0", ep, want)) return 0;
    CFTypeRef j = fetch_json(url, 1);
    if (!j) return 0;
    const void *qs = jget(j, "quotes");
    bput(o, "<response><result type=\"getsymbol\"><list>");
    for (CFIndex i = 0; i < jcount(qs); i++) {
        const void *q = jidx(qs, i);
        char s[64];
        if (!jstr(jget(q, "symbol"), s, sizeof s) || !sym_ok(s)) continue;
        bput(o, "<quote><symbol>%s</symbol>", s);
        if (jget(q, "longname")) put_str(o, "name", jget(q, "longname")); else put_str(o, "name", jget(q, "shortname"));
        put_str(o, "sname", jget(q, "shortname"));
        put_str(o, "exchange", jget(q, "exchDisp"));
        bput(o, "</quote>");
    }
    bput(o, "</list></result></response>");
    CFRelease(j);
    return 1;
}

static int do_chart(const char *in, buf_t *o) {
    static const struct { const char *app, *range, *ival; } map[] = {
        { "1d", "1d", "5m" }, { "5d", "5d", "15m" }, { "1m", "1mo", "1d" }, { "3m", "3mo", "1d" },
        { "6m", "6mo", "1d" }, { "1y", "1y", "1d" }, { "2y", "2y", "1wk" }, { "5y", "5y", "1wk" },
        { "10y", "10y", "1mo" },
    };
    char sym[64], rng[16], es[96], url[300];
    const char *p = in;
    if (!next_elem(&p, "symbol", sym, sizeof sym) || !sym_ok(sym)) return 0;
    p = in;
    if (!next_elem(&p, "range", rng, sizeof rng)) return 0;
    unsigned k;
    for (k = 0; k < sizeof map / sizeof *map && strcmp(rng, map[k].app); k++) {}
    if (k == sizeof map / sizeof *map) k = 0;
    url_escape(sym, es, sizeof es);
    if (!sfmt(url, sizeof url, YF "/v8/finance/chart/%s?range=%s&interval=%s", es, map[k].range, map[k].ival)) return 0;
    CFTypeRef j = fetch_json(url, 1);
    const void *r = chart_result(j), *m = jget(r, "meta");
    const void *reg = jget(jget(m, "currentTradingPeriod"), "regular");
    double op, cl, gmt;
    if (!jnum(jget(reg, "start"), &op) || !jnum(jget(reg, "end"), &cl) || !jnum(jget(m, "gmtoffset"), &gmt)) {
        if (j) CFRelease(j);
        return 0;
    }
    const void *ts = jget(r, "timestamp"), *q = jidx(jget(jget(r, "indicators"), "quote"), 0);
    const void *cs = jget(q, "close"), *vs = jget(q, "volume");
    buf_t pts = { 0 };
    int n = 0;
    for (CFIndex i = 0; i < jcount(ts) && n < MAX_POINTS; i++) {
        double t, c, v = 0;
        if (!jnum(jidx(ts, i), &t) || !jnum(jidx(cs, i), &c)) continue;
        jnum(jidx(vs, i), &v);
        bput(&pts, "<point timestamp=\"%.0f\" close=\"%.4f\" volume=\"%.0f\"/>", t, c, v);
        n++;
    }
    bput(o, "<response><result type=\"getchart\"><list count=\"%d\"><meta><symbol>%s</symbol>"
            "<marketopen>%.0f</marketopen><marketclose>%.0f</marketclose><gmtoffset>%.0f</gmtoffset></meta>%s"
            "</list></result></response>", n, sym, op, cl, gmt, pts.p ? pts.p : "");
    free(pts.p);
    CFRelease(j);
    return !pts.bad;
}

static int do_news(const char *in, buf_t *o) {
    char sym[64], es[96], url[300];
    const char *p = strstr(in, "<list>");
    bput(o, "<feed><list>");
    if (p && next_elem(&p, "symbol", sym, sizeof sym) && sym_ok(sym)) {
        url_escape(sym, es, sizeof es);
        if (!sfmt(url, sizeof url, YF "/v1/finance/search?q=%s&quotesCount=0&newsCount=10", es)) return 0;
        CFTypeRef j = fetch_json(url, 1);
        if (!j) return 0;
        const void *ns = jget(j, "news");
        for (CFIndex i = 0; i < jcount(ns); i++) {
            const void *it = jidx(ns, i);
            char title[512], pub[128], link[1024];
            double t;
            if (!jstr(jget(it, "title"), title, sizeof title) || !jstr(jget(it, "link"), link, sizeof link) ||
                strncmp(link, "https://", 8)) continue;
            if (!jnum(jget(it, "providerPublishTime"), &t)) t = 0;
            jstr(jget(it, "publisher"), pub, sizeof pub);

            bput(o, "<item><id>%ld</id><title>", (long)i + 1);
            bput_xml(o, title);
            if (pub[0]) { bput(o, " ("); bput_xml(o, pub); bput(o, ")"); }
            bput(o, "</title><summary></summary><link>");
            bput_xml(o, link);
            bput(o, "</link><timestamp>%.0f</timestamp></item>", t);
        }
        CFRelease(j);
    }
    bput(o, "</list></feed>");
    return 1;
}

static int answer(const char *in, buf_t *out) {
    char type[32];
    if (!in || !query_type(in, type, sizeof type)) return 0;
    int ok = !strcmp(type, "getquotes") ? do_quotes(in, out) : !strcmp(type, "getsymbol") ? do_symbol(in, out)
           : !strcmp(type, "getchart") ? do_chart(in, out) : !strcmp(type, "getnews") ? do_news(in, out) : 0;
    return ok && !out->bad;
}

static int np_match(id request) {
    if (!np_url_is(request, S_HOST, S_PATH)) return 0;
    char *t = np_query_param(request, "apptype");
    int ok = t && !strcmp(t, "finance");
    free(t);
    return ok;
}
static char *np_extract(id request) { return np_body(request, 64 * 1024); }
static int np_answer(const char *in, buf_t *out) { return answer(in, out); }

__attribute__((constructor))
static void skeuse_stocks_init(void) {
    static const char *const procs[] = { "Stocks", "SpringBoard", NULL };
    if (!np_setup(procs, OFF_PATH)) return;
    if (!(S_HOST = C.StrCreate(NULL, "iphone-wu.apple.com", kCFStringEncodingUTF8)) ||
        !(S_PATH = C.StrCreate(NULL, "/dgw", kCFStringEncodingUTF8))) return;
    np_start();
}
