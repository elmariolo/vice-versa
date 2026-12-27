package com.viceversa.app;

/**
 * El protocolo con el link del PC. Los mismos numeros estan en src/menu_protocol.h del link.
 * TCP binario: tipo (1 byte), largo del contenido (4 bytes, big endian), contenido.
 */
final class Protocol {
    private Protocol() {}

    /** El puerto en el telefono. "adb reverse" lo lleva al link en el PC. */
    static final int PORT = 27290;
    static final int VERSION = 4;  // 2: the game's ringtones; 3: the app opens itself; 4: the game's pictures

    // PC -> app
    /** Una imagen del menu del juego en JPEG, 512x1024. */
    static final int FRAME = 1;
    /** 2 bytes: el telefono del juego esta a la vista (0/1), se ve el telefono real (0/1). */
    static final int STATE = 2;
    /** Sin contenido: la app pasa a segundo plano. */
    static final int HIDE = 3;
    // Texts: u16 length + UTF-8. Numbers big endian.
    /** u8 state (0 none, 1 ringing, 2 connected), text caller, text status. */
    static final int CALL = 4;
    /** u32 uid, text header, text body. */
    static final int NOTICE = 5;
    /** u32 uid: the game took the notification away. */
    static final int NOTICE_GONE = 6;
    // The game's ringtones (protocol 2).
    /** u16 count, then per ringtone: u32 cue, u32 FNV-1a of the file, u32 its size. */
    static final int RINGTONE_LIST = 7;
    /** u32 cue, u32 FNV-1a, then the Ogg Opus file. */
    static final int RINGTONE = 8;
    /** u32 cue: the game made that ringtone's sound (the call that comes next rings with it). */
    static final int RINGTONE_PLAY = 9;
    /** u32 cue: a ringtone tried in the phone's Settings plays, with no call (0: it stopped). */
    static final int RINGTONE_PREVIEW = 10;
    /** No body: come to the front ("Display over other apps"; if not, the PC opens it with adb). */
    static final int OPEN = 11;
    /** u64 picture id, then its PNG: the game's app icons and contact pictures. */
    static final int ICON = 12;

    // app -> PC
    /** 4 bytes: version del protocolo. */
    static final int HELLO = 0x81;
    /** 2 bytes: la app esta en primer plano (0/1), lo hizo el usuario (0/1). */
    static final int FOREGROUND = 0x82;
    /** 1 byte: un boton para el telefono del juego (los de abajo). */
    static final int BUTTON = 0x83;
    /** u16 count, then the u32 cues of the ringtones the app does not have. */
    static final int RINGTONE_NEED = 0x84;

    // Los botones. Los mismos numeros estan en src/game_menu.h del link (MenuButton).
    static final int UP = 1, DOWN = 2, LEFT = 3, RIGHT = 4, ACCEPT = 5, BACK = 6;

    /** Un mensaje mas grande que esto es un error. */
    static final int MAX_SIZE = 8 << 20;
}
