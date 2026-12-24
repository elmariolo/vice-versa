// The game's phone menu on its way to the app: the render hooks write the menu that the game
// draws, the link reads it. The other way of link.h.
#pragma once
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <cstring>

#include "link.h"  // kPictureW, kPictureH, kPictureBytes

// Los botones que la app manda con sus gestos. Los mismos numeros estan en Protocol.java.
enum MenuButton : uint8_t { kMenuUp = 1, kMenuDown, kMenuLeft, kMenuRight, kMenuAccept, kMenuBack, kMenuButtons };
constexpr const char *kMenuButtonNames[kMenuButtons] = {"", "Up", "Down", "Left", "Right", "Accept", "Back"};  // also the keys in the ini

struct GameMenu {
    std::atomic<uint64_t> alive;    // GetTickCount64 del juego en su ultimo frame
    std::atomic<uint32_t> frame;    // numero de la imagen completa mas nueva, 0: ninguna
    std::atomic<uint32_t> visible;  // 1: el telefono del juego esta en pantalla
    std::atomic<uint32_t> android;  // 1: en el telefono del juego se ve el telefono real (T)
    std::atomic<uint32_t> request;  // del link: 1 mostrar el telefono real, 2 mostrar el menu del juego
    Queue<uint8_t, 64> buttons;     // del link: botones de la app (MenuButton) para pulsar en el juego
    uint8_t picture[3][kPictureBytes];  // RGBA, la imagen n esta en el lugar n % 3

    // El juego corre y dibuja frames.
    bool live() const { return GetTickCount64() - alive < 2000; }

    // Add-on: llenar esto y despues llamar a publish().
    uint8_t *next() { return picture[(frame + 1) % 3]; }
    void publish() { frame.store(frame + 1, std::memory_order_release); }

    // Link: copia la imagen mas nueva si no es la numero `seen`, con filas a `pitch` bytes.
    bool read(uint32_t &seen, uint8_t *out, size_t pitch) const {
        for (int tries = 0; tries < 4; ++tries) {
            const uint32_t n = frame.load(std::memory_order_acquire);
            if (!n || n == seen) return false;
            for (int y = 0; y < kPictureH; ++y)
                std::memcpy(out + y * pitch, picture[n % 3] + size_t(y) * kPictureW * 4, size_t(kPictureW) * 4);
            std::atomic_thread_fence(std::memory_order_acquire);
            // Su lugar se vuelve a escribir solo despues de dos imagenes nuevas completas.
            if (frame.load(std::memory_order_relaxed) - n < 2) {
                seen = n;
                return true;
            }
        }
        return false;
    }
};

// The one menu of this DLL, filled with zeros at the start.
inline GameMenu *open_menu() {
    static GameMenu menu{};
    return &menu;
}
