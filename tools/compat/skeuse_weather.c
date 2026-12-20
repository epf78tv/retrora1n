#define NP_NAME   "skeuse_weather"
#define NP_CLASS  "SkeuSEWeatherProtocol"
#include "skeuse_netproto.h"

#define OFF_PATH  "/private/var/tmp/skeuse_no_weather"
#define CACHE     "/var/mobile/Library/Caches/com.skeuse.weather_cities.plist"
#define ID_BASE   1000000000u

static CFStringRef S_HOST, S_LIVE_HOST, S_PATH, S_CITY, S_STATE, S_COUNTRY, S_LAT, S_LON;
static CFMutableDictionaryRef g_names;

static uint32_t enc_id(double lat, double lon) {
    if (lat < -90 || lat > 90 || lon < -180 || lon > 180) return 0;
    uint32_t la = (uint32_t)((lat + 90.0) * 100.0 + 0.5), lo = (uint32_t)((lon + 180.0) * 100.0 + 0.5);
    if (la > 18000) la = 18000;
    if (lo > 36000) lo = 36000;
    return ID_BASE + la * 36001u + lo;
}

static const struct { uint32_t woeid; double lat, lon; const char *city, *state, *country; } kDefaults[] = {
    { 2388327,  37.3230, -122.0322, "Cupertino", "California", "United States" },
    { 12797509, 37.3230, -122.0322, "Cupertino", "California", "United States" },
    { 2502265,  37.3688, -122.0363, "Sunnyvale", "California", "United States" },
    { 2459115,  40.7128,  -74.0060, "New York", "New York", "United States" },
    { 2487956,  37.7749, -122.4194, "San Francisco", "California", "United States" },
    { 2442047,  34.0522, -118.2437, "Los Angeles", "California", "United States" },
    { 2379574,  41.8781,  -87.6298, "Chicago", "Illinois", "United States" },
    { 2490383,  47.6062, -122.3321, "Seattle", "Washington", "United States" },
    { 1118370,  35.6895,  139.6917, "Tokyo", "Tokyo", "Japan" },
    { 1113469,  26.2124,  127.6809, "Okinawa", "Okinawa", "Japan" },
    { 8676,     53.5461, -113.4938, "Edmonton", "Alberta", "Canada" },
    { 3369,     45.4215,  -75.6972, "Ottawa", "Ontario", "Canada" },
    { 4118,     43.6532,  -79.3832, "Toronto", "Ontario", "Canada" },
    { 44418,    51.5074,   -0.1278, "London", "England", "United Kingdom" },
    { 615702,   48.8566,    2.3522, "Paris", "Ile-de-France", "France" },
    { 638242,   52.5200,   13.4050, "Berlin", "Berlin", "Germany" },
    { 1105779, -33.8688,  151.2093, "Sydney", "New South Wales", "Australia" },
    { 2151330,  39.9042,  116.4074, "Beijing", "Beijing", "China" },
    { 1132599,  37.5665,  126.9780, "Seoul", "Seoul", "South Korea" },
};

typedef struct { uint32_t id; double lat, lon; char city[128], state[128], country[128]; } place_t;

static CFStringRef id_key(uint32_t idv) {
    char k[16];
    unsigned n = idv, i = sizeof k - 1;
    k[i] = 0;
    do { k[--i] = (char)('0' + n % 10); n /= 10; } while (n && i);
    return C.StrCreate(NULL, k + i, kCFStringEncodingUTF8);
}

static CFStringRef cache_path_str(void) {
    int (*op)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
    if (op) {
        int fd = op(CACHE, 0x0209 , 0644);
        if (fd >= 0) { close(fd); return C.StrCreate(NULL, CACHE, kCFStringEncodingUTF8); }
    }
    char *(*ge)(const char *) = (char *(*)(const char *))dlsym(RTLD_DEFAULT, "getenv");
    const char *td = ge ? ge("TMPDIR") : NULL;
    if (td && *td) {
        char buf[256];
        snprintf(buf, sizeof buf, "%.200s/com.skeuse.weather_cities.plist", td);
        return C.StrCreate(NULL, buf, kCFStringEncodingUTF8);
    }
    return C.StrCreate(NULL, CACHE, kCFStringEncodingUTF8);
}

static void names_load(void) {
    if (g_names) return;
    CFStringRef path = cache_path_str();
    id d = path ? MSG1(id, R.getClass("NSDictionary"), "dictionaryWithContentsOfFile:", id, (id)path) : NULL;
    if (path) CFRelease(path);
    g_names = d && CFGetTypeID(d) == C.DictType() ? C.MDictCopy(NULL, 0, d)
                                                    : C.MDictCreate(NULL, 0, C.DKeyCB, C.DValCB);
}

static void names_put(const place_t *p) {
    pthread_mutex_lock(&g_mtx);
    names_load();
    CFMutableDictionaryRef e = g_names ? C.MDictCreate(NULL, 0, C.DKeyCB, C.DValCB) : NULL;
    CFStringRef k = e ? id_key(p->id) : NULL;
    if (e && k) {
        const char *sv[3] = { p->city, p->state, p->country };
        CFStringRef sk[3] = { S_CITY, S_STATE, S_COUNTRY };
        for (int i = 0; i < 3; i++) {
            CFStringRef v = C.StrCreate(NULL, sv[i], kCFStringEncodingUTF8);
            if (v) { C.DictSet(e, sk[i], v); CFRelease(v); }
        }
        CFNumberRef la = C.NumCreate(NULL, kCFNumberDoubleType, &p->lat), lo = C.NumCreate(NULL, kCFNumberDoubleType, &p->lon);
        if (la) { C.DictSet(e, S_LAT, la); CFRelease(la); }
        if (lo) { C.DictSet(e, S_LON, lo); CFRelease(lo); }
        C.DictSet(g_names, k, e);
        CFStringRef path = cache_path_str();
        if (path) {
            MSG2(BOOL_, (id)g_names, "writeToFile:atomically:", id, (id)path, BOOL_, 1);
            CFRelease(path);
        }
    }
    if (k) CFRelease(k);
    if (e) CFRelease(e);
    pthread_mutex_unlock(&g_mtx);
}

static int resolve(uint32_t idv, place_t *p) {
    memset(p, 0, sizeof *p);
    p->id = idv;
    for (unsigned i = 0; i < sizeof kDefaults / sizeof *kDefaults; i++)
        if (kDefaults[i].woeid == idv) {
            p->lat = kDefaults[i].lat; p->lon = kDefaults[i].lon;
            strlcpy(p->city, kDefaults[i].city, sizeof p->city);
            strlcpy(p->state, kDefaults[i].state, sizeof p->state);
            strlcpy(p->country, kDefaults[i].country, sizeof p->country);
            return 1;
        }
    int ok = 0;
    if (idv >= ID_BASE && idv <= ID_BASE + 18000u * 36001u + 36000u) {
        uint32_t v = idv - ID_BASE;
        p->lat = (double)(v / 36001u) / 100.0 - 90.0;
        p->lon = (double)(v % 36001u) / 100.0 - 180.0;
        ok = 1;
    }
    pthread_mutex_lock(&g_mtx);
    names_load();
    CFStringRef k = g_names ? id_key(idv) : NULL;
    const void *e = k ? C.DictGet(g_names, k) : NULL;
    if (e) {
        jstr(C.DictGet(e, S_CITY), p->city, sizeof p->city);
        jstr(C.DictGet(e, S_STATE), p->state, sizeof p->state);
        jstr(C.DictGet(e, S_COUNTRY), p->country, sizeof p->country);
        if (!ok) ok = jnum(C.DictGet(e, S_LAT), &p->lat) && jnum(C.DictGet(e, S_LON), &p->lon);
    }
    if (k) CFRelease(k);
    pthread_mutex_unlock(&g_mtx);
    return ok;
}

static int ycode(int w, int day) {
    switch (w) {
    case 0: return day ? 32 : 31;
    case 1: return day ? 34 : 33;
    case 2: return day ? 30 : 29;
    case 3: return 26;
    case 45: case 48: return 20;
    case 51: case 53: case 55: return 9;
    case 56: case 57: return 8;
    case 61: case 63: return 11;
    case 65: return 12;
    case 66: case 67: return 10;
    case 71: return 14;
    case 73: case 75: return 16;
    case 77: return 18;
    case 80: case 81: return day ? 39 : 40;
    case 82: return 40;
    case 85: return 41;
    case 86: return 42;
    case 95: return day ? 37 : 4;
    case 96: case 99: return 3;
    default: return 3200;
    }
}

static int dow(const char *ymd) {
    static const int t[] = { 0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4 };
    int y = (int)R.strtol_(ymd, NULL, 10), m = (int)R.strtol_(ymd + 5, NULL, 10), d = (int)R.strtol_(ymd + 8, NULL, 10);
    if (m < 1 || m > 12) return 1;
    if (m < 3) y--;
    return (y + y / 4 - y / 100 + y / 400 + t[m - 1] + d) % 7 + 1;
}

static const char *hhmm(const char *iso, char out[6]) {
    const char *t = iso ? strstr(iso, "T") : NULL;
    if (!t || strlen(t) < 6) { memcpy(out, "00:00", 6); return out; }
    memcpy(out, t + 1, 5); out[5] = 0;
    return out;
}

static int geocode(const char *query, buf_t *b, int limit1, place_t *first) {
    char q[512], url[1024];
    url_escape(query, q, sizeof q);
    buf_t u = { 0 };
    bput(&u, "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=%d&format=json", q, limit1 ? 1 : 10);
    if (u.bad || !u.p) { free(u.p); return 0; }
    strlcpy(url, u.p, sizeof url);
    free(u.p);
    CFTypeRef j = fetch_json(url, 0);
    const void *res = jget(j, "results");
    int found = 0;
    for (CFIndex i = 0; res && i < C.ArrCount(res) && i < 10; i++) {
        const void *r = jidx(res, i);
        place_t p = { 0 };
        if (!jnum(jget(r, "latitude"), &p.lat) || !jnum(jget(r, "longitude"), &p.lon)) continue;
        if (!(p.id = enc_id(p.lat, p.lon))) continue;
        jstr(jget(r, "name"), p.city, sizeof p.city);
        jstr(jget(r, "admin1"), p.state, sizeof p.state);
        jstr(jget(r, "country"), p.country, sizeof p.country);
        char cc[8];
        jstr(jget(r, "country_code"), cc, sizeof cc);
        names_put(&p);
        if (first && !found) *first = p;
        found++;
        if (!b) { if (limit1) break; continue; }
        bput(b, "<location");
        if (!limit1) {
            bput(b, " city=\""); bput_xml(b, p.city); bput(b, "\" country=\""); bput_xml(b, p.country);
            bput(b, "\" countryAbbr=\""); bput_xml(b, cc); bput(b, "\" state=\""); bput_xml(b, p.state);
            bput(b, "\" stateAbbr=\""); bput_xml(b, p.state);
            bput(b, "\" locationID=\"%.4f,%.4f\"", p.lat, p.lon);
        }
        bput(b, " woeid=\"%u\"/>", p.id);
    }
    if (j) CFRelease(j);
    return found;
}

static int forecast(place_t *p, buf_t *fc, buf_t *hr) {
    buf_t u = { 0 };
    bput(&u, "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,weather_code,wind_speed_10m,apparent_temperature,is_day"
             "&hourly=temperature_2m,precipitation_probability,weather_code,is_day"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,precipitation_probability_max"
             "&timezone=auto&forecast_days=7", p->lat, p->lon);
    if (u.bad || !u.p) return 0;
    CFTypeRef j = fetch_json(u.p, 0);
    free(u.p);
    const void *cur = jget(j, "current"), *daily = jget(j, "daily"), *hourly = jget(j, "hourly");
    double temp, code, wind = 0, feel, isday = 1, off = 0;
    char now[32], t1[6], t2[6], t3[6], s1[32], s2[32];
    if (!cur || !daily || !jnum(jget(cur, "temperature_2m"), &temp) || !jnum(jget(cur, "weather_code"), &code) ||
        !jstr(jget(cur, "time"), now, sizeof now)) {
        if (j) CFRelease(j);
        return 0;
    }
    jnum(jget(cur, "wind_speed_10m"), &wind);
    if (!jnum(jget(cur, "apparent_temperature"), &feel)) feel = temp;
    jnum(jget(cur, "is_day"), &isday);
    jnum(jget(j, "utc_offset_seconds"), &off);
    jstr(jidx(jget(daily, "sunrise"), 0), s1, sizeof s1);
    jstr(jidx(jget(daily, "sunset"), 0), s2, sizeof s2);

    int offh = (int)(off >= 0 ? (off + 1800.0) / 3600.0 : (off - 1800.0) / 3600.0);

    bput(fc, "<location woeid=\"%u\" city=\"", p->id);
    bput_xml(fc, p->city); bput(fc, "\" state=\""); bput_xml(fc, p->state); bput(fc, "\" country=\"");
    bput_xml(fc, p->country);
    bput(fc, "\" locationID=\"%.4f,%.4f\" latitude=\"%.4f\" longitude=\"%.4f\">"
             "<currently time24=\"%s\" sunrise24=\"%s\" sunset24=\"%s\" timezone=\"GMT%+d\" moonphase=\"0\""
             " moonfacevisible=\"0\" temp=\"%d\" windSpeed=\"%d\" windChill=\"%d\" heatIndex=\"%d\">"
             "<condition code=\"%d\"/></currently>"
             "<forecast><extended_forecast_url>https://open-meteo.com</extended_forecast_url>",
         p->lat, p->lon, p->lat, p->lon, hhmm(now, t1), hhmm(s1, t2), hhmm(s2, t3), offh,
         (int)(temp < 0 ? temp - 0.5 : temp + 0.5), (int)(wind + 0.5),
         (int)(feel < 0 ? feel - 0.5 : feel + 0.5), (int)(feel < 0 ? feel - 0.5 : feel + 0.5),
         ycode((int)code, isday != 0));
    const void *dt = jget(daily, "time");
    for (CFIndex i = 0; dt && i < C.ArrCount(dt) && i < 7; i++) {
        char ymd[16];
        double hi, lo, dc, pop = 0;
        if (!jstr(jidx(dt, i), ymd, sizeof ymd) || !jnum(jidx(jget(daily, "temperature_2m_max"), i), &hi) ||
            !jnum(jidx(jget(daily, "temperature_2m_min"), i), &lo) || !jnum(jidx(jget(daily, "weather_code"), i), &dc))
            break;
        jnum(jidx(jget(daily, "precipitation_probability_max"), i), &pop);
        bput(fc, "<day dayOfWeek=\"%d\" poP=\"%d\"><temp high=\"%d\" low=\"%d\"/><condition code=\"%d\"/></day>",
             dow(ymd), (int)(pop + 0.5), (int)(hi < 0 ? hi - 0.5 : hi + 0.5), (int)(lo < 0 ? lo - 0.5 : lo + 0.5),
             ycode((int)dc, 1));
    }
    bput(fc, "</forecast></location>");

    bput(hr, "<location woeid=\"%u\"><hourlyforecast>", p->id);
    const void *ht = jget(hourly, "time");
    CFIndex start = -1, n = ht ? C.ArrCount(ht) : 0;
    for (CFIndex i = 0; i < n; i++) {
        char h[32];
        if (jstr(jidx(ht, i), h, sizeof h) && strlen(h) >= 13 && !memcmp(h, now, 13)) { start = i; break; }
    }
    for (CFIndex i = start, k = 0; start >= 0 && i < n && k < 24; i++, k++) {
        char h[32], t[6];
        double ht_, hc, hp = 0, hd = 1;
        if (!jstr(jidx(ht, i), h, sizeof h) || !jnum(jidx(jget(hourly, "temperature_2m"), i), &ht_) ||
            !jnum(jidx(jget(hourly, "weather_code"), i), &hc))
            break;
        jnum(jidx(jget(hourly, "precipitation_probability"), i), &hp);
        jnum(jidx(jget(hourly, "is_day"), i), &hd);
        bput(hr, "<hour time24=\"%s\"><condition code=\"%d\" poP=\"%d\" temp=\"%d\"/></hour>",
             hhmm(h, t), ycode((int)hc, hd != 0), (int)(hp + 0.5), (int)(ht_ < 0 ? ht_ - 0.5 : ht_ + 0.5));
    }
    bput(hr, "</hourlyforecast></location>");
    if (j) CFRelease(j);
    return 1;
}

static int quoted_after(const char *q, const char *key, char *out, size_t cap) {
    const char *k = strstr(q, key);
    if (!k) return 0;
    k += strlen(key);
    while (*k == ' ' || *k == '=') k++;
    char quote = *k;
    if (quote != '"' && quote != '\'') return 0;
    const char *e = k + 1;
    size_t i = 0;
    while (*e && *e != quote && i + 1 < cap) out[i++] = *e++;
    out[i] = 0;
    return *e == quote;
}

static int num_after(const char *q, const char *key, double *v) {
    const char *k = strstr(q, key);
    if (!k) return 0;
    char *end;
    *v = R.strtod_(k + strlen(key), &end);
    return end != k + strlen(key);
}

static int answer(const char *q, buf_t *out) {
    bput(out, "<?xml version=\"1.0\" encoding=\"UTF-8\"?><query>");
    if (strstr(q, "yql.query.multi")) {

        bput(out, "<meta><meta><weather><units tempUnits=\"C\" distanceUnits=\"km\"/>"
                  "<yahoo_mobile_url>https://open-meteo.com</yahoo_mobile_url>"
                  "<twc_mobile_url>https://open-meteo.com</twc_mobile_url></weather></meta>"
                  "<meta><weather><units tempUnits=\"C\" distanceUnits=\"km\"/></weather></meta></meta><results>");
        place_t pl[16];
        int np = 0;
        double la, lo;
        const char *in = strstr(q, "woeid in (");
        if (in && strstr(in, "partner.weather.locations")) {

            char text[256];
            if (quoted_after(in, "query", text, sizeof text) && geocode(text, NULL, 1, &pl[0])) np = 1;
        } else if (in) {
            const char *s = in + 10;
            while (*s && *s != ')' && np < 16) {
                char *end;
                long v = R.strtol_(s, &end, 10);
                if (end == s) { s++; continue; }
                if (v > 0 && resolve((uint32_t)v, &pl[np])) np++;
                s = end;
            }
        } else {

            const char *semi = strstr(q, ";"), *s = strstr(q, "where ");
            if (!s) s = q;
            while (np < 16 && (s = strstr(s, "woeid")) != NULL && (!semi || s < semi)) {
                s += 5;
                while (*s == ' ') s++;
                if (*s != '=') continue;
                s++;
                while (*s == ' ' || *s == '\'' || *s == '"') s++;
                char *end;
                long v = R.strtol_(s, &end, 10);
                if (end != s && v > 0 && resolve((uint32_t)v, &pl[np])) np++;
                if (end != s) s = end;
            }
        }
        if (!np && num_after(q, "lat=", &la) && num_after(q, "lon=", &lo)) {
            memset(&pl[0], 0, sizeof pl[0]);
            pl[0].lat = la; pl[0].lon = lo;
            if ((pl[0].id = enc_id(la, lo))) {
                resolve(pl[0].id, &pl[0]);
                if (!pl[0].city[0]) strlcpy(pl[0].city, "Current Location", sizeof pl[0].city);
                np = 1;
            }
        }
        buf_t fc = { 0 }, hr = { 0 };
        int ok = 0;
        for (int i = 0; i < np; i++) ok += forecast(&pl[i], &fc, &hr);
        bput(out, "<results>%s</results><results>%s</results>", fc.p ? fc.p : "", hr.p ? hr.p : "");
        free(fc.p); free(hr.p);
        if (!ok) return 0;
    } else if (strstr(q, "partner.weather.locations")) {
        char text[256];
        if (!quoted_after(q, "query", text, sizeof text)) return 0;
        bput(out, "<results>");
        geocode(text, out, strstr(q, "limit 1") != NULL, NULL);
    } else if (strstr(q, "partner.weather.forecasts")) {
        double la, lo;
        uint32_t idv;
        if (!num_after(q, "lat=", &la) || !num_after(q, "lon=", &lo) || !(idv = enc_id(la, lo))) return 0;
        bput(out, "<results><location woeid=\"%u\"/>", idv);
    } else {
        return 0;
    }
    bput(out, "</results></query>");
    return !out->bad;
}

typedef void (*cp_add_fn)(id, SEL, id, SEL, id);
typedef void (*cp_rem_fn)(id, SEL, id, id);
static cp_add_fn g_orig_cp_add;
static cp_rem_fn g_orig_cp_rem;
static int g_cp_hooked;

static id remap_reach_host(id host) {
    if (host && CFGetTypeID(host) == C.StrType() &&
        C.StrCmp((CFStringRef)host, S_HOST, kCFCompareCaseInsensitive) == kCFCompareEqualTo)
        return (id)S_LIVE_HOST;
    return host;
}
static void hook_cp_add(id self, SEL _cmd, id obs, SEL sel, id host) {
    id nh = remap_reach_host(host);
    if (nh != host) np_trace("reach-add-remapped ", "open-meteo");
    if (g_orig_cp_add) g_orig_cp_add(self, _cmd, obs, sel, nh);
}
static void hook_cp_rem(id self, SEL _cmd, id obs, id host) {
    if (g_orig_cp_rem) g_orig_cp_rem(self, _cmd, obs, remap_reach_host(host));
}
static void weather_try_hook_reach(void) {
    if (g_cp_hooked || !S_LIVE_HOST) return;
    Class cls = R.getClass("CPNetworkObserver");
    if (!cls) return;
    void *(*getMeth)(Class, SEL) = (void *(*)(Class, SEL))dlsym(RTLD_DEFAULT, "class_getInstanceMethod");
    void *(*setImp)(void *, void *) = (void *(*)(void *, void *))dlsym(RTLD_DEFAULT, "method_setImplementation");
    if (!getMeth || !setImp) return;
    void *m_add = getMeth(cls, SELN("addObserver:selector:forHostname:"));
    void *m_rem = getMeth(cls, SELN("removeObserver:forHostname:"));
    if (m_add) g_orig_cp_add = (cp_add_fn)setImp(m_add, (void *)hook_cp_add);
    if (m_rem) g_orig_cp_rem = (cp_rem_fn)setImp(m_rem, (void *)hook_cp_rem);
    g_cp_hooked = 1;
    np_trace("reach-hooked ", "CPNetworkObserver");
}
static void weather_on_add_image(const struct mach_header *mh, intptr_t slide) {
    (void)mh; (void)slide;
    if (!g_cp_hooked) weather_try_hook_reach();
}

static int np_match(id request) { return np_url_is(request, S_HOST, S_PATH); }
static char *np_extract(id request) { return np_query_param(request, "q"); }
static int np_answer(const char *in, buf_t *out) {
    int ok = answer(in, out);
    char t[320]; size_t n = 0;
    const char *w = in ? strstr(in, "where (") : NULL;
    if (!w && in) w = strstr(in, "where ");
    const char *src = w ? w : in;
    for (const char *q = ok ? "OK: " : "FAIL: "; *q && n < 10; q++) t[n++] = *q;
    for (const char *q = src; q && *q && n < sizeof t - 1; q++) t[n++] = (unsigned char)*q < 0x20 ? ' ' : *q;
    t[n] = 0; np_trace("weather-answer ", t);
    return ok;
}

__attribute__((constructor))
static void skeuse_weather_init(void) {
    static const char *const procs[] = { "Weather", "SpringBoard", NULL };
    np_trace("weather-ctor ", "");
    const char *(*gp)(void) = (const char *(*)(void))dlsym(RTLD_DEFAULT, "getprogname");
    if (gp && strcmp(gp(), "Weather") == 0) {
        int (*op)(const char *, int, ...) = (int (*)(const char *, int, ...))dlsym(RTLD_DEFAULT, "open");
        int *(*ep)(void) = (int *(*)(void))dlsym(RTLD_DEFAULT, "__error");
        char *(*ge)(const char *) = (char *(*)(const char *))dlsym(RTLD_DEFAULT, "getenv");
        int e_tmp = -1, e_pref = -1;
        const char *td = ge ? ge("TMPDIR") : NULL;
        if (op) {
            int f1 = op("/private/var/mobile/Applications/D09A179B-3967-4A45-9CBA-14E21F6402D9/tmp/skeuse_probe", 0x0209, 0666);
            if (f1 >= 0) { close(f1); e_tmp = 0; } else e_tmp = ep ? *ep() : -2;
            int f2 = op("/private/var/mobile/Library/Preferences/com.apple.weather.plist", 0);
            if (f2 >= 0) { close(f2); e_pref = 0; } else e_pref = ep ? *ep() : -2;
        }
        char pbuf[120];
        snprintf(pbuf, sizeof pbuf, "tmp%d-pref%d-td%d", e_tmp, e_pref, (td && *td) ? 1 : 0);
        np_trace("wprobe-", pbuf);
    }
    if (!np_setup(procs, OFF_PATH)) { np_trace("weather-setup-returned0 ", ""); return; }
    static const struct { CFStringRef *s; const char *v; } str[] = {
        { &S_HOST, "apple-mobile.query.yahooapis.com" }, { &S_LIVE_HOST, "api.open-meteo.com" }, { &S_PATH, "/v1/yql" }, { &S_CITY, "city" },
        { &S_STATE, "state" }, { &S_COUNTRY, "country" }, { &S_LAT, "lat" }, { &S_LON, "lon" },
    };
    for (unsigned i = 0; i < sizeof str / sizeof *str; i++)
        if (!(*str[i].s = C.StrCreate(NULL, str[i].v, kCFStringEncodingUTF8))) return;
    np_start();
    weather_try_hook_reach();
    _dyld_register_func_for_add_image(weather_on_add_image);
}
