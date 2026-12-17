#define _GNU_SOURCE

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>

#include "rime.h"
#include "protocols/input-method-unstable-v2-client-protocol.h"
#include "protocols/virtual-keyboard-unstable-v1-client-protocol.h"

#ifndef BYGGRIME_VERSION
#define BYGGRIME_VERSION "unknown"
#endif

#define RIME_SHARED_DATA_DIR "/usr/share/rime-data"
#define MAX_PREEDIT 1024
#define MAX_COMMIT 4096
#define MAX_CANDIDATES 9
#define POPUP_FONT "/usr/share/fonts/noto/NotoSansCJK-Regular.ttc"
#define POPUP_BG 0xE61C1410u
#define POPUP_BORDER 0xFF7A5A3Eu
#define POPUP_TEXT 0xFFF2E4CCu
#define POPUP_LABEL 0xFF9C8B72u
#define POPUP_SELECTED 0xFFE2682Cu
#define POPUP_SELECTED_TEXT 0xFF1C1410u
#define POPUP_RADIUS 8
#define POPUP_SELECTED_RADIUS 6
#define POPUP_LABEL_GAP 6
#define SCHEMA_PINYIN "byggrime_pinyin"
#define SCHEMA_ZIRJMA "byggrime_zirjma"
#define DEFAULT_SCHEMA SCHEMA_ZIRJMA

static const char *const supported_schemas[] = {
    SCHEMA_PINYIN,
    SCHEMA_ZIRJMA,
};

static const char *const schema_files[] = {
    SCHEMA_PINYIN ".schema.yaml",
    SCHEMA_ZIRJMA ".schema.yaml",
};

static const char default_config_text[] =
    "# byggrime Rime schema\n"
    "# byggrime_zirjma = 自然码双拼（默认）\n"
    "# byggrime_pinyin = 全拼\n"
    "# script = simplified（简体，默认）或 traditional（繁体）\n"
    "# punctuation = fullwidth（中文标点，默认）或 halfwidth（英文标点）\n"
    "# Shift 中英文状态: $XDG_RUNTIME_DIR/byggrime-mode（en/zh）\n"
    "# 修改后重启 byggrime 生效\n"
    "schema = byggrime_zirjma\n"
    "script = simplified\n"
    "punctuation = fullwidth\n";

enum {
    RG_SHIFT = 1 << 0,
    RG_LOCK = 1 << 1,
    RG_CTRL = 1 << 2,
    RG_ALT = 1 << 3,
    RG_SUPER = 1 << 6,
};

struct ime_state {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_seat *seat;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct zwp_input_method_manager_v2 *input_method_manager;
    struct zwp_input_method_v2 *input_method;
    struct zwp_input_method_keyboard_grab_v2 *keyboard_grab;
    struct zwp_virtual_keyboard_manager_v1 *virtual_keyboard_manager;
    /* input-method-v2 has no forward_key; re-inject through this keyboard. */
    struct zwp_virtual_keyboard_v1 *virtual_keyboard;
    struct wl_surface *popup_surface;
    struct zwp_input_popup_surface_v2 *popup;
    struct wl_buffer *popup_buffer;
    bool popup_busy;
    bool popup_visible;
    bool popup_dirty;

    struct xkb_context *xkb_context;
    struct xkb_keymap *xkb_keymap;
    struct xkb_state *xkb_state;
    uint32_t mods_depressed;
    uint32_t mods_latched;
    uint32_t mods_locked;
    uint32_t mods_group;
    bool keymap_ready;
    bool virtual_keyboard_ready;
    bool english;
    bool traditional;
    bool halfwidth_punctuation;
    unsigned shift_down;
    bool shift_used;

    unsigned char forwarded[KEY_MAX + 1];

    RimeApi *rime;
    RimeSessionId session;
    RimeContext context;
    bool context_valid;
    int active;
    int running;
    uint32_t serial;
    char preedit[MAX_PREEDIT];

    char config_dir[PATH_MAX];
    char data_dir[PATH_MAX];
    char schema_id[64];
    char mode_path[PATH_MAX];
    FT_Library ft;
    FT_Face face;
    bool font_ready;
};

static char published_mode_path[PATH_MAX];

void byggrime_bind_input_method(void *data, struct zwp_input_method_v2 *im);
void byggrime_bind_keyboard_grab(
    void *data, struct zwp_input_method_keyboard_grab_v2 *grab);

static void fail(const char *message) {
    fprintf(stderr, "byggrime: %s\n", message);
    exit(EXIT_FAILURE);
}

static void mkdir_p(char *path) {
    for (char *p = path + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            mkdir(path, 0755);
            *p = '/';
        }
    }
    mkdir(path, 0755);
}

static void prepare_dirs(struct ime_state *s) {
    const char *home = getenv("HOME");
    const char *runtime = getenv("XDG_RUNTIME_DIR");

    if (!home || !*home) {
        fail("HOME is not set");
    }
    if (snprintf(s->config_dir, sizeof(s->config_dir), "%s/.config/byggrime",
                 home) >= (int)sizeof(s->config_dir) ||
        snprintf(s->data_dir, sizeof(s->data_dir),
                 "%s/.local/share/byggrime", home) >=
            (int)sizeof(s->data_dir)) {
        fail("home directory path is too long");
    }
    if (runtime && *runtime) {
        if (snprintf(s->mode_path, sizeof(s->mode_path),
                     "%s/byggrime-mode", runtime) >=
            (int)sizeof(s->mode_path)) {
            fail("runtime directory path is too long");
        }
    } else if (snprintf(s->mode_path, sizeof(s->mode_path), "%s/mode",
                        s->data_dir) >= (int)sizeof(s->mode_path)) {
        fail("mode path is too long");
    }
    snprintf(published_mode_path, sizeof(published_mode_path), "%s",
             s->mode_path);
    mkdir_p(s->config_dir);
    mkdir_p(s->data_dir);
}

static void publish_mode(struct ime_state *s) {
    char temp_path[PATH_MAX];
    FILE *file;

    if (snprintf(temp_path, sizeof(temp_path), "%s.tmp", s->mode_path) >=
        (int)sizeof(temp_path)) {
        return;
    }
    file = fopen(temp_path, "w");
    if (!file) {
        return;
    }
    fputs(s->english ? "en\n" : "zh\n", file);
    if (fclose(file) != 0) {
        unlink(temp_path);
        return;
    }
    if (rename(temp_path, s->mode_path) != 0) {
        unlink(temp_path);
    }
}

static void remove_published_mode(void) {
    if (published_mode_path[0]) {
        unlink(published_mode_path);
    }
}

static void handle_termination_signal(int number) {
    remove_published_mode();
    _exit(128 + number);
}

static void install_mode_cleanup(void) {
    struct sigaction action;

    atexit(remove_published_mode);
    memset(&action, 0, sizeof(action));
    action.sa_handler = handle_termination_signal;
    sigemptyset(&action.sa_mask);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
    sigaction(SIGQUIT, &action, NULL);
}

static char *trim(char *text) {
    char *end;

    while (isspace((unsigned char)*text)) {
        ++text;
    }
    end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1])) {
        --end;
    }
    *end = '\0';
    return text;
}

static bool valid_schema_id(const char *schema) {
    for (size_t i = 0; i < sizeof(supported_schemas) / sizeof(supported_schemas[0]);
         ++i) {
        if (strcmp(schema, supported_schemas[i]) == 0) {
            return true;
        }
    }
    return false;
}

static char *read_whole_file(const char *path, size_t *size) {
    FILE *file = fopen(path, "rb");
    long length;
    char *data;

    if (!file) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0 ||
        length > 1024 * 1024) {
        fclose(file);
        return NULL;
    }
    rewind(file);
    data = malloc((size_t)length + 1);
    if (!data) {
        fclose(file);
        return NULL;
    }
    if (fread(data, 1, (size_t)length, file) != (size_t)length) {
        free(data);
        fclose(file);
        return NULL;
    }
    data[length] = '\0';
    fclose(file);
    *size = (size_t)length;
    return data;
}

static bool write_if_changed(const char *path, const char *data, size_t size) {
    char *old;
    size_t old_size = 0;
    bool same;
    bool ok;
    FILE *file;

    old = read_whole_file(path, &old_size);
    same = old && old_size == size && memcmp(old, data, size) == 0;
    free(old);
    if (same) {
        return false;
    }
    file = fopen(path, "wb");
    if (!file) {
        fprintf(stderr, "byggrime: write %s: %s\n", path, strerror(errno));
        return false;
    }
    ok = fwrite(data, 1, size, file) == size;
    if (fclose(file) != 0) {
        ok = false;
    }
    if (!ok) {
        fprintf(stderr, "byggrime: write %s failed\n", path);
    }
    return ok;
}

static bool timespec_after(const struct timespec *a, const struct timespec *b) {
    return a->tv_sec > b->tv_sec ||
           (a->tv_sec == b->tv_sec && a->tv_nsec > b->tv_nsec);
}

static bool installed_schemes_need_rebuild(struct ime_state *s) {
    bool needed = false;

    for (size_t i = 0; i < sizeof(schema_files) / sizeof(schema_files[0]); ++i) {
        char schema_path[PATH_MAX];
        char prism_path[PATH_MAX];
        struct stat schema_stat;
        struct stat prism_stat;

        snprintf(schema_path, sizeof(schema_path), "%s/%s", s->data_dir,
                 schema_files[i]);
        if (stat(schema_path, &schema_stat) != 0) {
            fprintf(stderr, "byggrime: missing installed Rime schema %s\n",
                    schema_path);
            continue;
        }
        snprintf(prism_path, sizeof(prism_path), "%s/build/%s.prism.bin",
                 s->data_dir, supported_schemas[i]);
        if (stat(prism_path, &prism_stat) != 0 ||
            timespec_after(&schema_stat.st_mtim, &prism_stat.st_mtim)) {
            needed = true;
        }
    }
    return needed;
}

static bool write_rime_schema_list(struct ime_state *s) {
    char path[PATH_MAX];
    char content[512];
    int length;

    snprintf(path, sizeof(path), "%s/default.custom.yaml", s->data_dir);
    length = snprintf(content, sizeof(content),
                      "# Generated by byggrime. Edit %s/config instead.\n"
                      "patch:\n"
                      "  schema_list:\n"
                      "    - schema: byggrime_pinyin\n"
                      "    - schema: byggrime_zirjma\n",
                      s->config_dir);
    if (length < 0 || length >= (int)sizeof(content)) {
        return false;
    }
    return write_if_changed(path, content, (size_t)length);
}

static void remove_tree(const char *path) {
    DIR *dir = opendir(path);
    struct dirent *entry;

    if (!dir) {
        unlink(path);
        return;
    }
    while ((entry = readdir(dir))) {
        char child[PATH_MAX];
        struct stat st;

        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >=
            (int)sizeof(child)) {
            continue;
        }
        if (lstat(child, &st) == 0 && S_ISDIR(st.st_mode)) {
            remove_tree(child);
        } else {
            unlink(child);
        }
    }
    closedir(dir);
    rmdir(path);
}

static void load_config(struct ime_state *s) {
    char path[PATH_MAX];
    char line[256];
    FILE *file;
    bool found = false;

    s->traditional = false;
    s->halfwidth_punctuation = false;
    snprintf(s->schema_id, sizeof(s->schema_id), "%s", DEFAULT_SCHEMA);
    snprintf(path, sizeof(path), "%s/config", s->config_dir);
    file = fopen(path, "r");
    if (!file) {
        file = fopen(path, "w");
        if (!file) {
            fprintf(stderr, "byggrime: create %s: %s\n", path, strerror(errno));
            return;
        }
        fputs(default_config_text, file);
        fclose(file);
        return;
    }
    while (fgets(line, sizeof(line), file)) {
        char *comment = strchr(line, '#');
        char *equals;
        char *key;
        char *value;

        if (comment) {
            *comment = '\0';
        }
        key = trim(line);
        if (!*key) {
            continue;
        }
        equals = strchr(key, '=');
        if (!equals) {
            continue;
        }
        *equals = '\0';
        key = trim(key);
        value = trim(equals + 1);
        if (strcmp(key, "schema") == 0) {
            if (!valid_schema_id(value)) {
                fprintf(stderr, "byggrime: unsupported schema '%s' in %s\n",
                        value, path);
                continue;
            }
            snprintf(s->schema_id, sizeof(s->schema_id), "%s", value);
            found = true;
        } else if (strcmp(key, "script") == 0) {
            if (strcmp(value, "simplified") == 0) {
                s->traditional = false;
            } else if (strcmp(value, "traditional") == 0) {
                s->traditional = true;
            } else {
                fprintf(stderr, "byggrime: unsupported script '%s' in %s\n",
                        value, path);
            }
        } else if (strcmp(key, "punctuation") == 0) {
            if (strcmp(value, "fullwidth") == 0) {
                s->halfwidth_punctuation = false;
            } else if (strcmp(value, "halfwidth") == 0) {
                s->halfwidth_punctuation = true;
            } else {
                fprintf(stderr,
                        "byggrime: unsupported punctuation '%s' in %s\n",
                        value, path);
            }
        }
    }
    fclose(file);
    if (!found) {
        fprintf(stderr, "byggrime: no valid schema in %s; using %s\n", path,
                s->schema_id);
    }
}

static void prepare_rime_files(struct ime_state *s) {
    bool changed = false;
    char build_dir[PATH_MAX];

    load_config(s);
    if (write_rime_schema_list(s)) {
        changed = true;
    }
    if (installed_schemes_need_rebuild(s)) {
        changed = true;
    }
    if (changed) {
        snprintf(build_dir, sizeof(build_dir), "%s/build", s->data_dir);
        remove_tree(build_dir);
    }
}

static void clear_context(struct ime_state *s) {
    if (s->context_valid) {
        rg_free_context(s->rime, &s->context);
        s->context_valid = false;
    }
}

static void refresh_context(struct ime_state *s) {
    RimeContext context;

    clear_context(s);
    if (s->rime && s->session &&
        rg_get_context(s->rime, s->session, &context)) {
        s->context = context;
        s->context_valid = true;
    }
}

static const char *current_preedit(struct ime_state *s) {
    if (s->context_valid && s->context.composition.preedit) {
        return s->context.composition.preedit;
    }
    return "";
}

static bool is_composing(struct ime_state *s) {
    return current_preedit(s)[0] != '\0' ||
           (s->context_valid && s->context.menu.num_candidates > 0);
}

static void collect_commit(struct ime_state *s, char *out, size_t capacity) {
    size_t used = 0;

    out[0] = '\0';
    if (!s->rime || !s->session) {
        return;
    }
    for (int i = 0; i < 8; ++i) {
        RimeCommit commit;
        size_t len;

        if (!rg_get_commit(s->rime, s->session, &commit)) {
            break;
        }
        if (commit.text) {
            len = strlen(commit.text);
            if (len < capacity - used) {
                memcpy(out + used, commit.text, len + 1);
                used += len;
            }
        }
        rg_free_commit(s->rime, &commit);
        if (used + 1 >= capacity) {
            break;
        }
    }
}

static void push_rime_state(struct ime_state *s, const char *commit) {
    char preedit[MAX_PREEDIT];
    int cursor;
    int length;
    bool changed;

    if (!s->active || !s->input_method) {
        return;
    }
    snprintf(preedit, sizeof(preedit), "%s", current_preedit(s));
    length = (int)strlen(preedit);
    cursor = length;
    if (s->context_valid && s->context.composition.cursor_pos >= 0) {
        cursor = s->context.composition.cursor_pos;
    }
    if (cursor > length) {
        cursor = length;
    }
    changed = strcmp(preedit, s->preedit) != 0;
    if (!changed && !commit[0]) {
        return;
    }

    zwp_input_method_v2_set_preedit_string(s->input_method, preedit, cursor,
                                           cursor);
    if (commit[0]) {
        zwp_input_method_v2_commit_string(s->input_method, commit);
    }
    zwp_input_method_v2_commit(s->input_method, s->serial);
    snprintf(s->preedit, sizeof(s->preedit), "%s", preedit);
}

static void popup_sync(struct ime_state *s);
static void cancel_rime(struct ime_state *s);
static void create_popup(struct ime_state *s);

static void popup_buffer_release(void *data, struct wl_buffer *buffer) {
    struct ime_state *s = data;

    if (s->popup_buffer != buffer) {
        return;
    }
    wl_buffer_destroy(buffer);
    s->popup_buffer = NULL;
    s->popup_busy = false;
    if (s->popup_dirty) {
        s->popup_dirty = false;
        popup_sync(s);
    }
}

static const struct wl_buffer_listener popup_buffer_listener = {
    .release = popup_buffer_release,
};

static bool load_font(struct ime_state *s) {
    if (s->font_ready) {
        return true;
    }
    if (FT_Init_FreeType(&s->ft) != 0) {
        fprintf(stderr, "byggrime: FreeType initialization failed\n");
        return false;
    }
    if (FT_New_Face(s->ft, POPUP_FONT, 2, &s->face) != 0 &&
        FT_New_Face(s->ft, POPUP_FONT, 0, &s->face) != 0) {
        fprintf(stderr, "byggrime: cannot load font %s\n", POPUP_FONT);
        FT_Done_FreeType(s->ft);
        s->ft = NULL;
        return false;
    }
    FT_Set_Pixel_Sizes(s->face, 0, 19);
    s->font_ready = true;
    return true;
}

static uint32_t next_codepoint(const char **text) {
    const unsigned char *p = (const unsigned char *)*text;
    uint32_t cp = *p++;
    int extra = 0;

    if (cp >= 0xF0) {
        cp &= 0x07;
        extra = 3;
    } else if (cp >= 0xE0) {
        cp &= 0x0F;
        extra = 2;
    } else if (cp >= 0xC0) {
        cp &= 0x1F;
        extra = 1;
    }
    while (extra-- > 0 && (*p & 0xC0) == 0x80) {
        cp = (cp << 6) | (*p++ & 0x3F);
    }
    *text = (const char *)p;
    return cp;
}

static int text_width(struct ime_state *s, const char *text) {
    int width = 0;

    while (*text) {
        uint32_t cp = next_codepoint(&text);
        if (FT_Load_Char(s->face, cp, FT_LOAD_DEFAULT) == 0) {
            width += s->face->glyph->advance.x >> 6;
        }
    }
    return width;
}

static void blend_pixel(uint32_t *pixels, int width, int height, int x, int y,
                        uint32_t color) {
    uint32_t source_alpha;
    uint32_t destination;
    uint32_t destination_alpha;
    uint32_t source_red, source_green, source_blue;
    uint32_t red, green, blue, alpha;

    if (x < 0 || x >= width || y < 0 || y >= height) {
        return;
    }
    source_alpha = (color >> 24) & 0xFF;
    if (!source_alpha) {
        return;
    }
    destination = pixels[y * width + x];
    destination_alpha = destination >> 24;
    source_red = (color >> 16) & 0xFF;
    source_green = (color >> 8) & 0xFF;
    source_blue = color & 0xFF;
    alpha = source_alpha +
            (destination_alpha * (255 - source_alpha) + 127) / 255;
    red = (source_red * source_alpha + 127) / 255 +
          (((destination >> 16) & 0xFF) * (255 - source_alpha) + 127) / 255;
    green = (source_green * source_alpha + 127) / 255 +
            (((destination >> 8) & 0xFF) * (255 - source_alpha) + 127) / 255;
    blue = (source_blue * source_alpha + 127) / 255 +
           ((destination & 0xFF) * (255 - source_alpha) + 127) / 255;
    pixels[y * width + x] = (alpha << 24) | (red << 16) | (green << 8) | blue;
}

static void draw_glyph(uint32_t *pixels, int width, int height,
                       const FT_Bitmap *bitmap, int x, int y, uint32_t color) {
    uint32_t base_alpha = (color >> 24) & 0xFF;

    for (int row = 0; row < (int)bitmap->rows; ++row) {
        int py = y + row;
        const unsigned char *src = bitmap->buffer + row * bitmap->pitch;

        if (py < 0 || py >= height) {
            continue;
        }
        for (int col = 0; col < (int)bitmap->width; ++col) {
            int px = x + col;
            uint32_t coverage = src[col];
            uint32_t alpha;

            if (!coverage || px < 0 || px >= width) {
                continue;
            }
            alpha = (base_alpha * coverage + 127) / 255;
            blend_pixel(pixels, width, height, px, py,
                        (color & 0x00FFFFFF) | (alpha << 24));
        }
    }
}

static void draw_text(struct ime_state *s, uint32_t *pixels, int width,
                      int height, int x, int baseline, const char *text,
                      uint32_t color) {
    while (*text) {
        uint32_t cp = next_codepoint(&text);
        FT_GlyphSlot glyph;

        if (FT_Load_Char(s->face, cp, FT_LOAD_RENDER) != 0) {
            continue;
        }
        glyph = s->face->glyph;
        if (glyph->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
            draw_glyph(pixels, width, height, &glyph->bitmap,
                       x + glyph->bitmap_left, baseline - glyph->bitmap_top,
                       color);
        }
        x += glyph->advance.x >> 6;
    }
}

static float rounded_rect_coverage(int px, int py, int x, int y, int w,
                                   int h, float radius) {
    float center_x = x + w * 0.5f;
    float center_y = y + h * 0.5f;
    float qx = fabsf(px + 0.5f - center_x) - (w * 0.5f - radius);
    float qy = fabsf(py + 0.5f - center_y) - (h * 0.5f - radius);
    float distance = hypotf(fmaxf(qx, 0.0f), fmaxf(qy, 0.0f)) +
                     fminf(fmaxf(qx, qy), 0.0f) - radius;

    if (distance >= 0.5f) {
        return 0.0f;
    }
    if (distance <= -0.5f) {
        return 1.0f;
    }
    return 0.5f - distance;
}

static void fill_rounded_rect(uint32_t *pixels, int width, int height, int x,
                              int y, int w, int h, float radius,
                              uint32_t color) {
    uint32_t base_alpha = (color >> 24) & 0xFF;

    for (int py = y; py < y + h; ++py) {
        for (int px = x; px < x + w; ++px) {
            float coverage = rounded_rect_coverage(px, py, x, y, w, h, radius);
            uint32_t alpha;

            if (coverage <= 0.0f) {
                continue;
            }
            alpha = (uint32_t)(base_alpha * coverage + 0.5f);
            if (!alpha) {
                continue;
            }
            blend_pixel(pixels, width, height, px, py,
                        (color & 0x00FFFFFF) | (alpha << 24));
        }
    }
}

static void stroke_rounded_rect(uint32_t *pixels, int width, int height, int x,
                                int y, int w, int h, float radius,
                                uint32_t color) {
    uint32_t base_alpha = (color >> 24) & 0xFF;

    for (int py = y; py < y + h; ++py) {
        for (int px = x; px < x + w; ++px) {
            float outer = rounded_rect_coverage(px, py, x, y, w, h, radius);
            float inner = rounded_rect_coverage(px, py, x + 1, y + 1,
                                                w - 2, h - 2,
                                                radius > 1.0f ? radius - 1.0f
                                                               : 0.0f);
            float coverage = outer - inner;
            uint32_t alpha;

            if (coverage <= 0.0f) {
                continue;
            }
            if (coverage > 1.0f) {
                coverage = 1.0f;
            }
            alpha = (uint32_t)(base_alpha * coverage + 0.5f);
            if (!alpha) {
                continue;
            }
            blend_pixel(pixels, width, height, px, py,
                        (color & 0x00FFFFFF) | (alpha << 24));
        }
    }
}

static void popup_render(struct ime_state *s) {
    RimeMenu *menu = &s->context.menu;
    char labels[MAX_CANDIDATES][32];
    char label_buf[16];
    int label_widths[MAX_CANDIDATES];
    int item_widths[MAX_CANDIDATES];
    int count = menu->num_candidates;
    int asc, desc, line_height, width, height, baseline;
    size_t size;
    int fd;

    if (count > MAX_CANDIDATES) {
        count = MAX_CANDIDATES;
    }
    if (count <= 0 || !s->popup_surface || !s->shm) {
        return;
    }
    asc = s->face->size->metrics.ascender >> 6;
    desc = s->face->size->metrics.descender >> 6;
    line_height = asc - desc;
    height = line_height + 14;
    baseline = 7 + asc;
    width = 24;
    for (int i = 0; i < count; ++i) {
        const char *text = menu->candidates[i].text;
        const char *label =
            s->context.select_labels ? s->context.select_labels[i] : NULL;

        if (!label) {
            snprintf(label_buf, sizeof(label_buf), "%d", i + 1);
            label = label_buf;
        }
        snprintf(labels[i], sizeof(labels[i]), "%s", label);
        label_widths[i] = text_width(s, labels[i]);
        item_widths[i] = label_widths[i] + POPUP_LABEL_GAP +
                         text_width(s, text ? text : "");
        width += item_widths[i] + (i ? 16 : 0);
    }
    size = (size_t)width * height * 4;
    fd = memfd_create("byggrime-popup", MFD_CLOEXEC);
    if (fd < 0) {
        return;
    }
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return;
    }
    uint32_t *pixels =
        mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED) {
        close(fd);
        return;
    }
    memset(pixels, 0, size);
    fill_rounded_rect(pixels, width, height, 0, 0, width, height, POPUP_RADIUS,
                      POPUP_BG);
    stroke_rounded_rect(pixels, width, height, 0, 0, width, height,
                        POPUP_RADIUS, POPUP_BORDER);
    for (int i = 0, x = 12; i < count; x += item_widths[i] + 16, ++i) {
        bool selected = i == menu->highlighted_candidate_index;
        const char *text = menu->candidates[i].text;

        if (selected) {
            fill_rounded_rect(pixels, width, height, x - 6, 4,
                              item_widths[i] + 12, height - 8,
                              POPUP_SELECTED_RADIUS, POPUP_SELECTED);
        }
        draw_text(s, pixels, width, height, x, baseline, labels[i],
                  selected ? POPUP_SELECTED_TEXT : POPUP_LABEL);
        draw_text(s, pixels, width, height,
                  x + label_widths[i] + POPUP_LABEL_GAP, baseline,
                  text ? text : "",
                  selected ? POPUP_SELECTED_TEXT : POPUP_TEXT);
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(s->shm, fd, (int32_t)size);
    if (!pool) {
        munmap(pixels, size);
        close(fd);
        return;
    }
    struct wl_buffer *buffer = wl_shm_pool_create_buffer(
        pool, 0, width, height, width * 4, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    munmap(pixels, size);
    close(fd);
    if (!buffer) {
        return;
    }
    s->popup_buffer = buffer;
    s->popup_busy = true;
    wl_buffer_add_listener(buffer, &popup_buffer_listener, s);
    wl_surface_attach(s->popup_surface, buffer, 0, 0);
    wl_surface_damage(s->popup_surface, 0, 0, width, height);
    wl_surface_commit(s->popup_surface);
    s->popup_visible = true;
    s->popup_dirty = false;
}

static void popup_hide(struct ime_state *s) {
    if (!s->popup_surface || !s->popup_visible) {
        return;
    }
    wl_surface_attach(s->popup_surface, NULL, 0, 0);
    wl_surface_commit(s->popup_surface);
    s->popup_visible = false;
}

static void destroy_popup(struct ime_state *s) {
    if (s->popup_surface) {
        popup_hide(s);
    }
    if (s->popup) {
        zwp_input_popup_surface_v2_destroy(s->popup);
        s->popup = NULL;
    }
    if (s->popup_surface) {
        wl_surface_destroy(s->popup_surface);
        s->popup_surface = NULL;
    }
    if (s->popup_buffer) {
        wl_buffer_destroy(s->popup_buffer);
        s->popup_buffer = NULL;
    }
    s->popup_busy = false;
    s->popup_visible = false;
    s->popup_dirty = false;
    if (s->display) {
        wl_display_flush(s->display);
    }
}

/*
 * Sway 1.12/SwayFX 0.6 can abort with an unmap-listener assertion when a
 * layer surface (for example fuzzel) is destroyed after an IME popup was
 * focused on it.  The popup object is normally created once at startup and
 * survives focus changes, so Sway keeps its long-lived popup focus listener
 * on that layer surface.  Destroy the popup object before forwarding a Mod4
 * shortcut, and cancel the composition so the input method is idle when the
 * next layer surface appears.  It is recreated lazily when candidates need
 * to be shown again.
 */
static void clear_composition_for_super(struct ime_state *s) {
    if (!is_composing(s) && !s->popup_visible && !s->popup) {
        return;
    }
    cancel_rime(s);
    push_rime_state(s, "");
    destroy_popup(s);
    if (s->display) {
        wl_display_flush(s->display);
    }
}

static void popup_sync(struct ime_state *s) {
    bool need_popup = !s->english && s->active && s->context_valid &&
                      s->context.menu.num_candidates > 0;

    if (!need_popup) {
        destroy_popup(s);
        s->popup_dirty = false;
        return;
    }
    if (!s->popup) {
        if (!s->font_ready) {
            return;
        }
        create_popup(s);
        if (!s->popup) {
            return;
        }
    }
    if (s->popup_busy) {
        s->popup_dirty = true;
        return;
    }
    if (s->font_ready) {
        popup_render(s);
    }
}

static bool feed_rime(struct ime_state *s, xkb_keysym_t sym, int mask) {
    char commit[MAX_COMMIT];
    bool handled;

    if (!s->rime || !s->session) {
        return false;
    }
    handled = rg_process_key(s->rime, s->session, (int)sym, mask);
    collect_commit(s, commit, sizeof(commit));
    refresh_context(s);
    push_rime_state(s, commit);
    popup_sync(s);
    return handled;
}

static void cancel_rime(struct ime_state *s) {
    char commit[MAX_COMMIT];

    if (!s->rime || !s->session) {
        return;
    }
    refresh_context(s);
    if (!is_composing(s)) {
        return;
    }
    rg_process_key(s->rime, s->session, XKB_KEY_Escape, 0);
    collect_commit(s, commit, sizeof(commit));
    refresh_context(s);
}

static void toggle_english(struct ime_state *s) {
    if (s->english) {
        s->english = false;
        publish_mode(s);
        return;
    }
    s->english = true;
    publish_mode(s);
    cancel_rime(s);
    push_rime_state(s, "");
    popup_sync(s);
}

static void apply_options(struct ime_state *s) {
    if (!s->rime || !s->session) {
        return;
    }
    if (strcmp(s->schema_id, SCHEMA_PINYIN) == 0) {
        rg_set_option(s->rime, s->session, "zh_hans", !s->traditional);
        rg_set_option(s->rime, s->session, "zh_hant", s->traditional);
        rg_set_option(s->rime, s->session, "zh_hant_hk", false);
        rg_set_option(s->rime, s->session, "zh_hant_tw", false);
    } else {
        rg_set_option(s->rime, s->session, "simplification",
                      !s->traditional);
    }
    rg_set_option(s->rime, s->session, "ascii_punct",
                  s->halfwidth_punctuation);
}

static void start_rime(struct ime_state *s) {
    if (access(RIME_SHARED_DATA_DIR "/default.yaml", R_OK) != 0) {
        fprintf(stderr,
                "byggrime: missing %s/default.yaml (install Rime data)\n",
                RIME_SHARED_DATA_DIR);
    }
    prepare_rime_files(s);
    s->rime = rg_api();
    if (!s->rime) {
        fprintf(stderr, "byggrime: rime_get_api() failed\n");
        return;
    }
    rg_initialize(s->rime, RIME_SHARED_DATA_DIR, s->data_dir);
    rg_deploy(s->rime);
    s->session = rg_create_session(s->rime);
    if (!s->session) {
        fprintf(stderr, "byggrime: Rime session creation failed\n");
    } else if (!rg_select_schema(s->rime, s->session, s->schema_id)) {
        fprintf(stderr, "byggrime: cannot select Rime schema %s\n",
                s->schema_id);
    } else {
        apply_options(s);
    }
}

static void ensure_rime_session(struct ime_state *s) {
    if (s->rime && !s->session) {
        s->session = rg_create_session(s->rime);
        if (s->session && !rg_select_schema(s->rime, s->session, s->schema_id)) {
            fprintf(stderr, "byggrime: cannot select Rime schema %s\n",
                    s->schema_id);
        } else if (s->session) {
            apply_options(s);
        }
    }
}

static void send_virtual_key(struct ime_state *s, uint32_t time, uint32_t key,
                             uint32_t state) {
    if (!s->virtual_keyboard || !s->virtual_keyboard_ready) {
        return;
    }
    zwp_virtual_keyboard_v1_key(s->virtual_keyboard, time, key, state);
}

static void sync_virtual_modifiers(struct ime_state *s) {
    if (!s->virtual_keyboard || !s->virtual_keyboard_ready) {
        return;
    }
    zwp_virtual_keyboard_v1_modifiers(s->virtual_keyboard, s->mods_depressed,
                                      s->mods_latched, s->mods_locked,
                                      s->mods_group);
}

static void forward_press(struct ime_state *s, uint32_t time, uint32_t key) {
    if (!s->virtual_keyboard || !s->virtual_keyboard_ready) {
        return;
    }
    send_virtual_key(s, time, key, WL_KEYBOARD_KEY_STATE_PRESSED);
    if (key <= KEY_MAX) {
        s->forwarded[key] = 1;
    }
}

static void release_forwarded_keys(struct ime_state *s) {
    for (uint32_t key = 0; key <= KEY_MAX; ++key) {
        if (s->forwarded[key]) {
            send_virtual_key(s, 0, key, WL_KEYBOARD_KEY_STATE_RELEASED);
            s->forwarded[key] = 0;
        }
    }
}

static int make_keymap_fd(const void *data, size_t size) {
    int fd = memfd_create("byggrime-keymap", MFD_CLOEXEC);
    void *map;

    if (fd < 0) {
        return -1;
    }
    if (ftruncate(fd, (off_t)size) < 0) {
        close(fd);
        return -1;
    }
    map = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        close(fd);
        return -1;
    }
    memcpy(map, data, size);
    munmap(map, size);
    return fd;
}

static void send_virtual_keymap(struct ime_state *s, const void *data,
                                size_t size) {
    int fd;

    if (!s->virtual_keyboard_manager || !s->seat) {
        return;
    }
    if (!s->virtual_keyboard) {
        s->virtual_keyboard =
            zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(
                s->virtual_keyboard_manager, s->seat);
    }
    fd = make_keymap_fd(data, size);
    if (fd < 0) {
        fprintf(stderr, "byggrime: virtual keyboard keymap: %s\n",
                strerror(errno));
        return;
    }
    zwp_virtual_keyboard_v1_keymap(s->virtual_keyboard,
                                   WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd,
                                   (uint32_t)size);
    close(fd);
    s->virtual_keyboard_ready = true;
    sync_virtual_modifiers(s);
}

static void install_keymap(struct ime_state *s, const char *data,
                           size_t size) {
    struct xkb_keymap *keymap;
    struct xkb_state *state;

    if (!s->xkb_context || !size) {
        return;
    }
    keymap = xkb_keymap_new_from_buffer(s->xkb_context, data, size,
                                        XKB_KEYMAP_FORMAT_TEXT_V1,
                                        XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (!keymap) {
        fprintf(stderr, "byggrime: invalid XKB keymap\n");
        return;
    }
    state = xkb_state_new(keymap);
    if (!state) {
        xkb_keymap_unref(keymap);
        return;
    }
    if (s->xkb_state) {
        xkb_state_unref(s->xkb_state);
    }
    if (s->xkb_keymap) {
        xkb_keymap_unref(s->xkb_keymap);
    }
    s->xkb_keymap = keymap;
    s->xkb_state = state;
    xkb_state_update_mask(s->xkb_state, s->mods_depressed, s->mods_latched,
                          s->mods_locked, 0, 0, s->mods_group);
    s->keymap_ready = true;
}

static bool is_modifier(xkb_keysym_t sym) {
    switch (sym) {
    case XKB_KEY_Shift_L: case XKB_KEY_Shift_R:
    case XKB_KEY_Control_L: case XKB_KEY_Control_R:
    case XKB_KEY_Alt_L: case XKB_KEY_Alt_R:
    case XKB_KEY_Meta_L: case XKB_KEY_Meta_R:
    case XKB_KEY_Super_L: case XKB_KEY_Super_R:
    case XKB_KEY_Hyper_L: case XKB_KEY_Hyper_R:
    case XKB_KEY_Caps_Lock: case XKB_KEY_Shift_Lock:
    case XKB_KEY_Num_Lock: case XKB_KEY_Scroll_Lock:
    case XKB_KEY_ISO_Level3_Shift: case XKB_KEY_ISO_Level5_Shift:
    case XKB_KEY_Mode_switch:
        return true;
    default:
        return false;
    }
}

static bool is_shift_key(xkb_keysym_t sym) {
    return sym == XKB_KEY_Shift_L || sym == XKB_KEY_Shift_R;
}

static bool is_punctuation_key(xkb_keysym_t sym) {
    if (sym < 0x21 || sym > 0x7E) {
        return false;
    }
    if ((sym >= XKB_KEY_0 && sym <= XKB_KEY_9) ||
        (sym >= XKB_KEY_A && sym <= XKB_KEY_Z) ||
        (sym >= XKB_KEY_a && sym <= XKB_KEY_z)) {
        return false;
    }
    return true;
}

static int rime_modifiers(struct ime_state *s) {
    int mask = 0;

    mask |= xkb_state_mod_name_is_active(s->xkb_state, XKB_MOD_NAME_SHIFT,
                                         XKB_STATE_MODS_EFFECTIVE) > 0
                ? RG_SHIFT : 0;
    mask |= xkb_state_mod_name_is_active(s->xkb_state, XKB_MOD_NAME_CAPS,
                                         XKB_STATE_MODS_EFFECTIVE) > 0
                ? RG_LOCK : 0;
    mask |= xkb_state_mod_name_is_active(s->xkb_state, XKB_MOD_NAME_CTRL,
                                         XKB_STATE_MODS_EFFECTIVE) > 0
                ? RG_CTRL : 0;
    mask |= xkb_state_mod_name_is_active(s->xkb_state, XKB_MOD_NAME_ALT,
                                         XKB_STATE_MODS_EFFECTIVE) > 0
                ? RG_ALT : 0;
    mask |= xkb_state_mod_name_is_active(s->xkb_state, XKB_MOD_NAME_LOGO,
                                         XKB_STATE_MODS_EFFECTIVE) > 0
                ? RG_SUPER : 0;
    return mask;
}

static void handle_key(struct ime_state *s, uint32_t time, uint32_t key,
                       uint32_t state) {
    xkb_keysym_t sym = XKB_KEY_NoSymbol;
    int mask;
    bool give_to_rime = false;

    if (!s->keyboard_grab || !s->active) {
        return;
    }
    if (s->keymap_ready && s->xkb_state) {
        sym = xkb_state_key_get_one_sym(s->xkb_state, key + 8);
    }
    if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
        if (key <= KEY_MAX && s->forwarded[key]) {
            s->forwarded[key] = 0;
            send_virtual_key(s, time, key, WL_KEYBOARD_KEY_STATE_RELEASED);
        }
        if (is_shift_key(sym)) {
            unsigned bit = sym == XKB_KEY_Shift_L ? 1u : 2u;
            if (s->shift_down & bit) {
                s->shift_down &= ~bit;
                if (!s->shift_down) {
                    if (!s->shift_used) {
                        toggle_english(s);
                    }
                    s->shift_used = false;
                }
            }
        }
        return;
    }
    if (state != WL_KEYBOARD_KEY_STATE_PRESSED ||
        !s->keymap_ready || !s->xkb_state) {
        return;
    }

    mask = rime_modifiers(s);
    if (mask & RG_SUPER) {
        clear_composition_for_super(s);
    }
    if (is_shift_key(sym)) {
        unsigned bit = sym == XKB_KEY_Shift_L ? 1u : 2u;
        if (!s->shift_down) {
            s->shift_used = false;
        } else if (s->shift_down & ~bit) {
            s->shift_used = true;
        }
        s->shift_down |= bit;
        forward_press(s, time, key);
        return;
    }
    if (s->shift_down) {
        s->shift_used = true;
    }
    if (!s->english && !is_modifier(sym) && s->rime && s->session &&
        (mask & (RG_CTRL | RG_ALT | RG_SUPER)) == 0) {
        bool composing = is_composing(s);
        bool starts_composition = sym >= XKB_KEY_a && sym <= XKB_KEY_z;
        if (composing || starts_composition || is_punctuation_key(sym)) {
            give_to_rime = feed_rime(s, sym, mask);
        }
    }
    if (!give_to_rime) {
        forward_press(s, time, key);
    }
}

static void release_grab(struct ime_state *s) {
    if (!s->keyboard_grab) {
        return;
    }
    release_forwarded_keys(s);
    s->shift_down = 0;
    s->shift_used = false;
    sync_virtual_modifiers(s);
    zwp_input_method_keyboard_grab_v2_release(s->keyboard_grab);
    s->keyboard_grab = NULL;
}

static void grab_keyboard(struct ime_state *s) {
    if (s->keyboard_grab || !s->input_method) {
        return;
    }
    s->keyboard_grab = zwp_input_method_v2_grab_keyboard(s->input_method);
    byggrime_bind_keyboard_grab(s, s->keyboard_grab);
}

static void create_popup(struct ime_state *s) {
    struct wl_region *empty;

    if (s->popup || s->popup_surface) {
        return;
    }
    if (!s->compositor || !s->shm || !s->input_method) {
        return;
    }
    /* The compositor owns popup placement; this surface carries no coordinates. */
    s->popup_surface = wl_compositor_create_surface(s->compositor);
    if (!s->popup_surface) {
        return;
    }
    empty = wl_compositor_create_region(s->compositor);
    if (empty) {
        wl_surface_set_input_region(s->popup_surface, empty);
        wl_region_destroy(empty);
    }
    s->popup = zwp_input_method_v2_get_input_popup_surface(
        s->input_method, s->popup_surface);
}

static void registry_handle_global(void *data, struct wl_registry *registry,
                                   uint32_t name, const char *interface,
                                   uint32_t version) {
    struct ime_state *s = data;

    (void)version;
    if (strcmp(interface, wl_seat_interface.name) == 0 && !s->seat) {
        s->seat = wl_registry_bind(registry, name, &wl_seat_interface, 1);
    } else if (strcmp(interface, wl_compositor_interface.name) == 0 &&
               !s->compositor) {
        s->compositor =
            wl_registry_bind(registry, name, &wl_compositor_interface, 1);
    } else if (strcmp(interface, wl_shm_interface.name) == 0 && !s->shm) {
        s->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
    } else if (strcmp(interface,
                      zwp_input_method_manager_v2_interface.name) == 0 &&
               !s->input_method_manager) {
        s->input_method_manager = wl_registry_bind(
            registry, name, &zwp_input_method_manager_v2_interface, 1);
    } else if (strcmp(interface,
                      zwp_virtual_keyboard_manager_v1_interface.name) == 0 &&
               !s->virtual_keyboard_manager) {
        s->virtual_keyboard_manager = wl_registry_bind(
            registry, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
    }
}

static void registry_handle_global_remove(void *data, struct wl_registry *reg,
                                          uint32_t name) {
    (void)data;
    (void)reg;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_handle_global,
    .global_remove = registry_handle_global_remove,
};

void byggrime_im_activate(void *data) {
    struct ime_state *s = data;

    s->active = 1;
    s->shift_down = 0;
    s->shift_used = false;
    s->preedit[0] = '\0';
    ensure_rime_session(s);
    cancel_rime(s);
    destroy_popup(s);
    grab_keyboard(s);
}

void byggrime_im_deactivate(void *data) {
    struct ime_state *s = data;

    s->active = 0;
    destroy_popup(s);
    cancel_rime(s);
    s->preedit[0] = '\0';
    release_grab(s);
}

void byggrime_im_done(void *data) {
    struct ime_state *s = data;

    ++s->serial;
}

void byggrime_im_unavailable(void *data) {
    struct ime_state *s = data;

    fprintf(stderr, "byggrime: input method became unavailable\n");
    s->running = 0;
}

void byggrime_grab_keymap(void *data, uint32_t format, int32_t fd,
                          uint32_t size) {
    struct ime_state *s = data;
    void *map;

    if (!s->keyboard_grab) {
        close(fd);
        return;
    }
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || !size) {
        close(fd);
        return;
    }
    map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) {
        fprintf(stderr, "byggrime: mmap keymap: %s\n", strerror(errno));
        return;
    }
    install_keymap(s, map, size);
    send_virtual_keymap(s, map, size);
    munmap(map, size);
}

void byggrime_grab_key(void *data, uint32_t time, uint32_t key,
                       uint32_t state) {
    handle_key(data, time, key, state);
}

void byggrime_grab_modifiers(void *data, uint32_t depressed, uint32_t latched,
                             uint32_t locked, uint32_t group) {
    struct ime_state *s = data;

    s->mods_depressed = depressed;
    s->mods_latched = latched;
    s->mods_locked = locked;
    s->mods_group = group;
    if (s->xkb_state) {
        xkb_state_update_mask(s->xkb_state, depressed, latched, locked, 0, 0,
                              group);
    }
    if (s->xkb_state && s->keyboard_grab &&
        (rime_modifiers(s) & RG_SUPER)) {
        clear_composition_for_super(s);
    }
    if (s->keyboard_grab) {
        sync_virtual_modifiers(s);
    }
}

static void print_usage(FILE *stream) {
    fprintf(stream,
            "Usage: byggrime [OPTION]\n"
            "\n"
            "Start the byggrime Wayland input method.\n"
            "\n"
            "Options:\n"
            "  -h, --help     Show this help and exit\n"
            "  -v, --version  Show version and exit\n");
}

int main(int argc, char **argv) {
    struct ime_state state = {
        .english = true,
    };
    int exit_code = EXIT_SUCCESS;

    if (argc == 2) {
        if (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0) {
            print_usage(stdout);
            return EXIT_SUCCESS;
        }
        if (strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "--version") == 0) {
            printf("byggrime %s\n", BYGGRIME_VERSION);
            return EXIT_SUCCESS;
        }
    }
    if (argc != 1) {
        print_usage(stderr);
        return EXIT_FAILURE;
    }

    state.running = 1;
    prepare_dirs(&state);
    install_mode_cleanup();
    publish_mode(&state);
    start_rime(&state);

    state.display = wl_display_connect(NULL);
    if (!state.display) {
        fail("cannot connect to Wayland (is WAYLAND_DISPLAY set?)");
    }
    state.xkb_context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (!state.xkb_context) {
        fail("cannot create XKB context");
    }
    state.registry = wl_display_get_registry(state.display);
    if (!state.registry) {
        fail("cannot get Wayland registry");
    }
    wl_registry_add_listener(state.registry, &registry_listener, &state);
    if (wl_display_roundtrip(state.display) < 0) {
        fail("Wayland roundtrip failed");
    }
    if (!state.seat || !state.input_method_manager) {
        fail("compositor lacks zwp_input_method_manager_v2");
    }
    if (!state.virtual_keyboard_manager) {
        fprintf(stderr,
                "byggrime: zwp_virtual_keyboard_manager_v1 missing; "
                "unhandled keys cannot be passed through\n");
    }
    state.input_method =
        zwp_input_method_manager_v2_get_input_method(state.input_method_manager,
                                                     state.seat);
    if (!state.input_method) {
        fail("cannot create input method");
    }
    byggrime_bind_input_method(&state, state.input_method);
    if (!state.compositor || !state.shm) {
        fprintf(stderr,
                "byggrime: candidate popup disabled (missing wl_compositor or "
                "wl_shm)\n");
    }
    load_font(&state);

    while (state.running && wl_display_dispatch(state.display) != -1) {
    }
    if (state.running) {
        fprintf(stderr, "byggrime: Wayland connection lost\n");
        exit_code = EXIT_FAILURE;
    }
    clear_context(&state);
    if (state.font_ready) {
        FT_Done_Face(state.face);
        FT_Done_FreeType(state.ft);
    }
    if (state.xkb_state) {
        xkb_state_unref(state.xkb_state);
    }
    if (state.xkb_keymap) {
        xkb_keymap_unref(state.xkb_keymap);
    }
    xkb_context_unref(state.xkb_context);
    wl_display_disconnect(state.display);
    return exit_code;
}
