#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <regex.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <curl/curl.h>
#include <errno.h>
#include "discord.h"
#include "crypto.h"

#define GIF_COUNT 3
#define DOWNLOAD_DIR "downloads"
#define MAX_FILE_SIZE 8000000  /* 8MB Discord free tier limit */

static const char *gif_urls[GIF_COUNT] = {
    "https://i.giphy.com/8JCIWBz8oRRLZmZhNn.webp",
    "https://i.giphy.com/JnCvIt3palAar1lCbJ.webp",
    "https://i.giphy.com/ekYPUkhu9a4UbgvCuL.webp"
};

static char bot_token[256] = {0};

/* ─── Hardcode token kamu di sini (GANTI DENGAN TOKEN BARU!) ─── */
static void load_bot_token(void) {
    snprintf(bot_token, sizeof(bot_token),
             "MTUyODMyMDkwNDg2NDczMTIzNw.Ga56WY.KjzhCI8LMXb6ojOZIEb3dWaer2R_c0Y_Q-RqJs");
    fprintf(stderr, "[TOKEN] Loaded (%zu chars)\n", strlen(bot_token));
}

/* ─── Cari file terbaru di folder (mp3 atau zip) ─── */
static char* find_latest_file(const char *dirpath, const char *ext) {
    DIR *dir = opendir(dirpath);
    if (!dir) return NULL;

    struct dirent *entry;
    char *latest = NULL;
    time_t latest_time = 0;

    while ((entry = readdir(dir)) != NULL) {
        if (!strstr(entry->d_name, ext)) continue;

        char fullpath[1024];
        snprintf(fullpath, sizeof(fullpath), "%s/%s", dirpath, entry->d_name);

        struct stat st;
        if (stat(fullpath, &st) == 0 && st.st_mtime > latest_time) {
            latest_time = st.st_mtime;
            free(latest);
            latest = strdup(fullpath);
        }
    }
    closedir(dir);
    return latest;
}

/* ─── Zip semua file di folder ─── */
static char* zip_album_folder(const char *folder, const char *album_name) {
    static char zip_path[1024];
    snprintf(zip_path, sizeof(zip_path), "%s/%s.zip", DOWNLOAD_DIR, album_name);

    /* Hapus zip lama kalau ada */
    unlink(zip_path);

    char cmd[2048];
    /* Zip semua file mp3 di folder, max compression */
    snprintf(cmd, sizeof(cmd),
             "cd \"%s\" && zip -9 -j \"%s\" *.mp3 2>&1",
             folder, zip_path);

    int ret = system(cmd);
    if (ret != 0) {
        fprintf(stderr, "[ZIP] Gagal membuat zip (code %d)\n", ret);
        return NULL;
    }

    struct stat st;
    if (stat(zip_path, &st) != 0) return NULL;

    fprintf(stderr, "[ZIP] %s (%ld bytes)\n", zip_path, st.st_size);
    return zip_path;
}

/* ─── Deteksi tipe URL Spotify ─── */
typedef enum { TYPE_TRACK, TYPE_ALBUM, TYPE_PLAYLIST, TYPE_UNKNOWN } spotify_type_t;

static spotify_type_t detect_spotify_type(const char *url) {
    if (strstr(url, "/track/"))  return TYPE_TRACK;
    if (strstr(url, "/album/"))  return TYPE_ALBUM;
    if (strstr(url, "/playlist/")) return TYPE_PLAYLIST;
    /* Fallback: kalau ada "spotify.com" tapi gak jelas, anggap track */
    if (strstr(url, "spotify.com")) return TYPE_TRACK;
    return TYPE_UNKNOWN;
}

/* ─── Upload file ke Discord ─── */
static int upload_to_discord(const char *filepath, const char *filename,
                              u64snowflake channel_id) {
    if (bot_token[0] == '\0') {
        fprintf(stderr, "[UPLOAD] ❌ Token kosong!\n");
        return -1;
    }

    struct stat st;
    if (stat(filepath, &st) != 0) {
        fprintf(stderr, "[UPLOAD] ❌ File gak ditemukan: %s\n", filepath);
        return -1;
    }
    fprintf(stderr, "[UPLOAD] %s (%ld bytes)\n", filepath, st.st_size);

    if (st.st_size > MAX_FILE_SIZE) {
        fprintf(stderr, "[UPLOAD] ❌ File >8MB, gak bisa upload\n");
        return -2;
    }

    CURL *curl = curl_easy_init();
    if (!curl) return -1;

    char url[256];
    snprintf(url, sizeof(url),
             "https://discord.com/api/v10/channels/%lu/messages", channel_id);

    curl_mime *mime = curl_mime_init(curl);
    curl_mimepart *part;

    part = curl_mime_addpart(mime);
    curl_mime_name(part, "content");
    curl_mime_data(part, "🎵 Download selesai!", CURL_ZERO_TERMINATED);

    part = curl_mime_addpart(mime);
    curl_mime_name(part, "file");
    curl_mime_filedata(part, filepath);
    curl_mime_filename(part, filename);

    /* Tentukan MIME type */
    if (strstr(filename, ".zip"))
        curl_mime_type(part, "application/zip");
    else if (strstr(filename, ".mp3"))
        curl_mime_type(part, "audio/mpeg");

    char auth_header[512];
    snprintf(auth_header, sizeof(auth_header), "Authorization: Bot %s", bot_token);
    struct curl_slist *headers = curl_slist_append(NULL, auth_header);

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_MIMEPOST, mime);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 120L);

    CURLcode res = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    fprintf(stderr, "[UPLOAD] HTTP %ld\n", http_code);

    curl_mime_free(mime);
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    return (res == CURLE_OK && http_code == 200) ? 0 : -1;
}

/* ─── Bersihin nama file/folder ─── */
static void sanitize_name(char *out, const char *in, size_t out_size) {
    size_t j = 0;
    for (size_t i = 0; in[i] && j < out_size - 1; i++) {
        if (in[i] == '/' || in[i] == '\\' || in[i] == ':' ||
            in[i] == '*' || in[i] == '?' || in[i] == '\"' ||
            in[i] == '<' || in[i] == '>' || in[i] == '|')
            out[j++] = '_';
        else
            out[j++] = in[i];
    }
    out[j] = '\0';
}

/* ─── Callback ─── */
void on_ready(struct discord *client, const struct discord_ready *event) {
    fprintf(stderr, "[akina] online sebagai %s#%s 🎉\n",
            event->user->username, event->user->discriminator);

    struct discord_create_guild_application_command params = {
        .name = "hai", .description = "Bot bakal nyapa kamu balik!"
    };
    discord_create_guild_application_command(
        client, event->application->id, 1528322418790367262, &params, NULL);

    mkdir(DOWNLOAD_DIR, 0755);
}

void on_message(struct discord *client, const struct discord_message *msg) {
    if (msg->author->bot) return;

    /* ─── ping ─── */
    if (strcasecmp(msg->content, "ping") == 0) {
        int idx = rand() % GIF_COUNT;
        struct discord_embed_image img = { .url = (char *)gif_urls[idx] };
        struct discord_embed embed = { .color = 0x4d6bfe, .image = &img };
        struct discord_embeds embeds = { .size = 1, .array = &embed };
        struct discord_create_message params = { .embeds = &embeds };
        discord_create_message(client, msg->channel_id, &params, NULL);
        return;
    }

    /* ─── dl <spotify_url> ─── */
    if (strncasecmp(msg->content, "dl ", 3) == 0) {
        const char *url = msg->content + 3;
        while (*url == ' ') url++;

        if (!strstr(url, "spotify.com")) {
            discord_create_message(client, msg->channel_id,
                &(struct discord_create_message){
                    .content = "❌ Link gak valid kak. Harus link Spotify ya."
                }, NULL);
            return;
        }

        spotify_type_t type = detect_spotify_type(url);

        if (type == TYPE_ALBUM || type == TYPE_PLAYLIST) {
            /* ─── Album/Playlist: download ke folder terpisah ─── */
            discord_create_message(client, msg->channel_id,
                &(struct discord_create_message){
                    .content = "📦 Album terdeteksi! Download semua lagu + zip... (mungkin 1-3 menit ya kak)"
                }, NULL);

            /* Bikin folder khusus album ini */
            char album_folder[512];
            snprintf(album_folder, sizeof(album_folder),
                     "%s/album_%ld", DOWNLOAD_DIR, time(NULL));
            mkdir(album_folder, 0755);

            pid_t pid = fork();
            if (pid == 0) {
                char cmd[2048];
                snprintf(cmd, sizeof(cmd),
                         "nice -n -10 ionice -c 2 -n 0 spotdl \"%s\" --output \"%s/\" --format mp3 --bitrate 128k 2>&1",
                         url, album_folder);
                freopen("/dev/null", "w", stdout);
                freopen("/dev/null", "w", stderr);
                execl("/bin/sh", "sh", "-c", cmd, NULL);
                _exit(1);
            }

            int status;
            waitpid(pid, &status, 0);

            /* Dapetin nama album dari folder */
            DIR *d = opendir(album_folder);
            char album_name[256] = "Album";
            if (d) {
                struct dirent *e;
                while ((e = readdir(d)) != NULL) {
                    char *dot = strstr(e->d_name, " - ");
                    if (dot && strstr(e->d_name, ".mp3")) {
                        size_t len = dot - e->d_name;
                        if (len < sizeof(album_name)) {
                            memcpy(album_name, e->d_name, len);
                            album_name[len] = '\0';
                        }
                        break;
                    }
                }
                closedir(d);
            }

            sanitize_name(album_name, album_name, sizeof(album_name));

            char *zip_file = zip_album_folder(album_folder, album_name);

            if (zip_file) {
                char zip_name[512];
                snprintf(zip_name, sizeof(zip_name), "%s.zip", album_name);

                int ret = upload_to_discord(zip_file, zip_name, msg->channel_id);
                if (ret == -2) {
                    discord_create_message(client, msg->channel_id,
                        &(struct discord_create_message){
                            .content = "⚠️ File zip >8MB, gak bisa upload ke Discord free tier 😢 Coba album yang lebih dikit lagunya ya."
                        }, NULL);
                } else if (ret != 0) {
                    discord_create_message(client, msg->channel_id,
                        &(struct discord_create_message){
                            .content = "⚠️ Gagal upload zip. Coba lagi ya kak."
                        }, NULL);
                }
            } else {
                discord_create_message(client, msg->channel_id,
                    &(struct discord_create_message){
                        .content = "⚠️ Gagal bikin zip. Mungkin gak ada lagu yang berhasil di-download."
                    }, NULL);
            }

            /* Bersihin folder temporary */
            char rm_cmd[1024];
            snprintf(rm_cmd, sizeof(rm_cmd), "rm -rf \"%s\"", album_folder);
            system(rm_cmd);
            return;
        }

        /* ─── Single Track ─── */
        discord_create_message(client, msg->channel_id,
            &(struct discord_create_message){
                .content = "🔍 Mencari lagu... (10-30 detik ya kak)"
            }, NULL);

        pid_t pid = fork();
        if (pid == 0) {
            char cmd[2048];
            snprintf(cmd, sizeof(cmd),
                     "nice -n -10 ionice -c 2 -n 0 spotdl \"%s\" --output %s/ --format mp3 --bitrate 128k 2>&1",
                     url, DOWNLOAD_DIR);
            freopen("/dev/null", "w", stdout);
            freopen("/dev/null", "w", stderr);
            execl("/bin/sh", "sh", "-c", cmd, NULL);
            _exit(1);
        }

        int status2;
        waitpid(pid, &status2, 0);

        char *latest_mp3 = find_latest_file(DOWNLOAD_DIR, ".mp3");

        if (latest_mp3) {
            char *basename = strrchr(latest_mp3, '/');
            if (basename) basename++; else basename = latest_mp3;

            int ret = upload_to_discord(latest_mp3, basename, msg->channel_id);
            if (ret == -2) {
                discord_create_message(client, msg->channel_id,
                    &(struct discord_create_message){
                        .content = "⚠️ File >8MB, gak bisa upload 😢 Coba lagu yang lebih pendek atau bitrate lebih rendah ya."
                    }, NULL);
            } else if (ret != 0) {
                discord_create_message(client, msg->channel_id,
                    &(struct discord_create_message){
                        .content = "⚠️ Gagal upload file ke Discord."
                    }, NULL);
            }
            free(latest_mp3);
        } else {
            discord_create_message(client, msg->channel_id,
                &(struct discord_create_message){
                    .content = "⚠️ Gagal download. Pastikan link valid & spotdl terinstall."
                }, NULL);
        }
        return;
    }

    /* ─── $<symbol>: crypto ─── */
    regex_t regex;
    if (regcomp(&regex, "^\\$[a-zA-Z]+$", REG_EXTENDED | REG_NOSUB) != 0) return;
    int matched = (regexec(&regex, msg->content, 0, NULL, 0) == 0);
    regfree(&regex);
    if (!matched) return;

    const char *raw = msg->content + 1;
    char symbol[32], price[64], volume[64], coinname[128], chart[256];
    size_t len = strlen(raw);
    if (len > sizeof(symbol) - 1) return;
    for (size_t i = 0; i < len; i++)
        symbol[i] = (char)toupper((unsigned char)raw[i]);
    symbol[len] = '\0';

    fetch_crypto_data(symbol, price, sizeof(price),
                      volume, sizeof(volume), coinname, sizeof(coinname),
                      chart, sizeof(chart));

    char chart_url[1024];
    snprintf(chart_url, sizeof(chart_url),
             "https://quickchart.io/chart?w=400&h=100&c={type:'sparkline',data:{datasets:[{data:[%s],borderColor:'%%234d6bfe',borderWidth:2,fill:false}]}}",
             chart);

    char content[512];
    if (strcmp(price, "N/A") == 0 || strcmp(price, "API") == 0 || strcmp(price, "Error") == 0)
        snprintf(content, sizeof(content), "⚠️ Gagal ambil data **%s**, coba lagi nanti ya.", symbol);
    else
        snprintf(content, sizeof(content),
                 "**%s**\n🪙 = $%s USD *(harga saat ini)*\n📈 = $%s *(volume 24 jam)*",
                 coinname, price, volume);

    struct discord_embed_image chart_img = { .url = chart_url };
    struct discord_embed embed = { .color = 0x00d166, .description = content, .image = &chart_img };
    struct discord_embeds embeds = { .size = 1, .array = &embed };
    struct discord_create_message params = { .embeds = &embeds };
    discord_create_message(client, msg->channel_id, &params, NULL);
}

void on_interaction(struct discord *client, const struct discord_interaction *event) {
    if (event->type != DISCORD_INTERACTION_APPLICATION_COMMAND) return;

    if (strcmp(event->data->name, "hai") == 0) {
        struct discord_interaction_response params = {
            .type = DISCORD_INTERACTION_CHANNEL_MESSAGE_WITH_SOURCE,
            .data = &(struct discord_interaction_callback_data){ .content = "HELLO" }
        };
        discord_create_interaction_response(client, event->id,
                                            event->token, &params, NULL);
    }
}

int main(void) {
    srand((unsigned)time(NULL));
    load_bot_token();

    struct discord *client = discord_config_init("config.json");
    if (!client) {
        fprintf(stderr, "Gagal init client. Udah bikin config.json?\n");
        return 1;
    }

    discord_add_intents(client, DISCORD_GATEWAY_MESSAGE_CONTENT);
    discord_set_on_ready(client, &on_ready);
    discord_set_on_message_create(client, &on_message);
    discord_set_on_interaction_create(client, &on_interaction);
    discord_run(client);
    return 0;
}
