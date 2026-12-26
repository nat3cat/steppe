// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
/*
 * CLAP extension: com.suppleaudio.editor-keys/1
 *
 * A plugin's editor that has the keyboard hands the keys it has no use for
 * to the host, so that Space, undo and the other shortcuts of the host work
 * there. Hosts that do not offer it lose nothing: the keys end in the editor.
 *
 * C ABI; depends only on the CLAP headers. All functions are main-thread.
 */
#pragma once

#include <clap/clap.h>

#ifdef __cplusplus
extern "C" {
#endif

static const CLAP_CONSTEXPR char CLAP_EXT_SUPPLE_EDITOR_KEYS[] = "com.suppleaudio.editor-keys/1";

/* The modifiers held. */
enum {
    CLAP_SUPPLE_KEY_SHIFT = 1 << 0,
    CLAP_SUPPLE_KEY_CTRL = 1 << 1,
    CLAP_SUPPLE_KEY_ALT = 1 << 2,
    CLAP_SUPPLE_KEY_SUPER = 1 << 3, /* Cmd on a Mac */
};

/* Set in a key that has no character: its USB HID usage ID (page 7) is in the
 * other bits. */
enum { CLAP_SUPPLE_KEY_USAGE = 1 << 30 };

typedef struct clap_host_supple_editor_keys {
    /* sizeof(clap_host_supple_editor_keys_t) of the header the host was built
     * with. Plugins must not call members beyond it; new members are only ever
     * appended. */
    uint32_t struct_size;

    /* [main-thread] A key pressed in the plugin's editor that did nothing
     * there: the unshifted character (Unicode; Enter 13, Escape 27, Delete
     * 127), or CLAP_SUPPLE_KEY_USAGE. Not called for a key typed into a text
     * field or a menu. */
    void(CLAP_ABI* unused)(const clap_host_t* host, uint32_t key, uint32_t modifiers);
} clap_host_supple_editor_keys_t;

#ifdef __cplusplus
}
#endif
