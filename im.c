/*
 * Wayland input-method glue.  Every callback forwards to main.c, where all
 * input-method policy and Rime handling live.
 */

#include <stdint.h>

#include "protocols/input-method-unstable-v2-client-protocol.h"

void byggrime_im_activate(void *data);
void byggrime_im_deactivate(void *data);
void byggrime_im_done(void *data);
void byggrime_im_unavailable(void *data);
void byggrime_grab_keymap(void *data, uint32_t format, int32_t fd,
                          uint32_t size);
void byggrime_grab_key(void *data, uint32_t time, uint32_t key,
                       uint32_t state);
void byggrime_grab_modifiers(void *data, uint32_t depressed, uint32_t latched,
                             uint32_t locked, uint32_t group);

static void im_activate(void *data, struct zwp_input_method_v2 *im) {
    byggrime_im_activate(data);
}
static void im_deactivate(void *data, struct zwp_input_method_v2 *im) {
    byggrime_im_deactivate(data);
}
static void im_surrounding_text(void *data, struct zwp_input_method_v2 *im,
                                const char *text, uint32_t cursor,
                                uint32_t anchor) {}
static void im_text_change_cause(void *data, struct zwp_input_method_v2 *im,
                                 uint32_t cause) {}
static void im_content_type(void *data, struct zwp_input_method_v2 *im,
                            uint32_t hint, uint32_t purpose) {}
static void im_done(void *data, struct zwp_input_method_v2 *im) {
    byggrime_im_done(data);
}
static void im_unavailable(void *data, struct zwp_input_method_v2 *im) {
    byggrime_im_unavailable(data);
}

static const struct zwp_input_method_v2_listener input_method_listener = {
    .activate = im_activate,
    .deactivate = im_deactivate,
    .surrounding_text = im_surrounding_text,
    .text_change_cause = im_text_change_cause,
    .content_type = im_content_type,
    .done = im_done,
    .unavailable = im_unavailable,
};

void byggrime_bind_input_method(void *data, struct zwp_input_method_v2 *im) {
    zwp_input_method_v2_add_listener(im, &input_method_listener, data);
}

static void grab_keymap(void *data, struct zwp_input_method_keyboard_grab_v2 *g,
                        uint32_t format, int32_t fd, uint32_t size) {
    byggrime_grab_keymap(data, format, fd, size);
}
static void grab_key(void *data, struct zwp_input_method_keyboard_grab_v2 *g,
                     uint32_t serial, uint32_t time, uint32_t key,
                     uint32_t state) {
    byggrime_grab_key(data, time, key, state);
}
static void grab_modifiers(void *data,
                           struct zwp_input_method_keyboard_grab_v2 *g,
                           uint32_t serial, uint32_t depressed,
                           uint32_t latched, uint32_t locked,
                           uint32_t group) {
    byggrime_grab_modifiers(data, depressed, latched, locked, group);
}
static void grab_repeat_info(void *data,
                             struct zwp_input_method_keyboard_grab_v2 *g,
                             int32_t rate, int32_t delay) {}

static const struct zwp_input_method_keyboard_grab_v2_listener
    keyboard_grab_listener = {
        .keymap = grab_keymap,
        .key = grab_key,
        .modifiers = grab_modifiers,
        .repeat_info = grab_repeat_info,
};

void byggrime_bind_keyboard_grab(
    void *data, struct zwp_input_method_keyboard_grab_v2 *grab) {
    zwp_input_method_keyboard_grab_v2_add_listener(grab,
                                                   &keyboard_grab_listener,
                                                   data);
}
