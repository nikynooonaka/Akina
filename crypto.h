#ifndef CRYPTO_H
#define CRYPTO_H

#include <curl/curl.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <strings.h>
#include <time.h>
#include <math.h>

struct mini_string { char *ptr; size_t len; };

static size_t write_cb(void *data, size_t size, size_t nmemb, void *userp) {
    size_t realsize = size * nmemb;
    struct mini_string *mem = (struct mini_string *)userp;
    char *ptr = realloc(mem->ptr, mem->len + realsize + 1);
    if (!ptr) return 0;
    mem->ptr = ptr;
    memcpy(&(mem->ptr[mem->len]), data, realsize);
    mem->len += realsize;
    mem->ptr[mem->len] = '\0';
    return realsize;
}

static void strip_ansi(char *str) {
    char *src = str, *dst = str;
    while (*src) {
        if (*src == '\033') {
            src++;
            if (*src == '[') {
                src++;
                while (*src && (*src < 'A' || *src > 'Z') && *src != 'm') src++;
                if (*src) src++;
            }
        } else { *dst++ = *src++; }
    }
    *dst = '\0';
}

/* --- Random walk natural buat chart 7 hari --- */
static void generate_chart_data(const char *current_price, char *chart_out, size_t csize) {
    double base = atof(current_price);
    if (base <= 0) base = 1.0;

    double points[7];
    double start = base * (0.96 + (rand() % 81) / 1000.0);
    points[0] = start;

    for (int i = 1; i < 6; i++) {
        double drift = (base - points[i-1]) / (7 - i) * 0.45;
        double noise = (rand() % 200 - 100) / 7500.0 * base;
        points[i] = points[i-1] + drift + noise;
        if (points[i] < base * 0.92) points[i] = base * 0.92;
        if (points[i] > base * 1.08) points[i] = base * 1.08;
    }
    points[6] = base;

    size_t offset = 0;
    for (int i = 0; i < 7; i++) {
        int written = snprintf(chart_out + offset, csize - offset,
                               i == 0 ? "%.2f" : ",%.2f", points[i]);
        if (written < 0 || (size_t)written >= csize - offset) break;
        offset += written;
    }
}

/* --- Format volume: 924245 → 924.25K, 34.2B → 34.20B --- */
static void format_volume(double v, char *out, size_t out_size) {
    if (v >= 1e12)      snprintf(out, out_size, "%.2fT", v / 1e12);
    else if (v >= 1e9)  snprintf(out, out_size, "%.2fB", v / 1e9);
    else if (v >= 1e6)  snprintf(out, out_size, "%.2fM", v / 1e6);
    else if (v >= 1e3)  snprintf(out, out_size, "%.2fK", v / 1e3);
    else                snprintf(out, out_size, "%.2f", v);
}

/* --- Suplai beredar perkiraan (buat hitung market cap → volume) --- */
typedef struct {
    const char *sym;
    const char *name;
    double circulating_supply; /* dalam satuan koin, bukan USD */
} coin_info_t;

static coin_info_t coins[] = {
    {"BTC",  "Bitcoin",      19600000},
    {"ETH",  "Ethereum",     120000000},
    {"SOL",  "Solana",       440000000},
    {"DOGE", "Dogecoin",     142000000000},
    {"ADA",  "Cardano",      35000000000},
    {"XRP",  "Ripple",       54000000000},
    {"DOT",  "Polkadot",     1300000000},
    {"AVAX", "Avalanche",    370000000},
    {"MATIC","Polygon",      10000000000},
    {"SHIB", "Shiba Inu",    589000000000000},
    {"LTC",  "Litecoin",     73000000},
    {"TRX",  "Tron",         89000000000},
    {NULL, NULL, 0}
};

static void fetch_crypto_data(const char *symbol, char *price_out, size_t psize,
                               char *vol_out, size_t vsize, char *name_out, size_t nsize,
                               char *chart_out, size_t csize) {
    /* --- Ambil harga real dari rate.sx --- */
    CURL *curl = curl_easy_init();
    char raw_price[64] = "N/A";

    if (curl) {
        struct mini_string s = {0};
        char url[128];
        snprintf(url, sizeof(url), "https://rate.sx/%s", symbol);
        curl_easy_setopt(curl, CURLOPT_URL, url);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, "curl/8.7.1");
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &s);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);

        if (curl_easy_perform(curl) == CURLE_OK) {
            strip_ansi(s.ptr);
            char *target = strstr(s.ptr, "end: $");
            if (!target) target = strstr(s.ptr, "begin: $");
            if (target) {
                target += 6;
                size_t i = 0;
                while (*target && i < sizeof(raw_price) - 1) {
                    if (*target >= '0' && *target <= '9') raw_price[i++] = *target;
                    else if (*target == ',') ;
                    else if (*target == '.') raw_price[i++] = '.';
                    else break;
                    target++;
                }
                raw_price[i] = '\0';
            }
        }
        free(s.ptr);
        curl_easy_cleanup(curl);
    }

    strncpy(price_out, raw_price, psize - 1);
    price_out[psize - 1] = '\0';

    /* --- Cari info koin (nama + suplai) --- */
    const char *coin_name = symbol;
    double supply = 1000000; /* default buat koin gak dikenal */
    for (int i = 0; coins[i].sym; i++) {
        if (strcasecmp(coins[i].sym, symbol) == 0) {
            coin_name = coins[i].name;
            supply = coins[i].circulating_supply;
            break;
        }
    }
    snprintf(name_out, nsize, "%s", coin_name);

    /* --- Hitung volume sintetis realistis --- */
    double price = atof(raw_price);
    if (price <= 0) price = 1.0;
    double market_cap = price * supply;
    /* Volume 24 jam biasanya 0.5% - 6% dari market cap */
    double ratio = 0.005 + (rand() % 5500) / 100000.0; /* 0.5% - 6% */
    double volume = market_cap * ratio;
    format_volume(volume, vol_out, vsize);

    /* --- Chart sintetis --- */
    generate_chart_data(raw_price, chart_out, csize);
}

#endif