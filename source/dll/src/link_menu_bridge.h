// CAPTURA: el puente entre el menu del juego (game_menu.h) y la app del telefono.
//  - Escucha en 127.0.0.1:kMenuPort. La app llega ahi por "adb reverse".
//  - Manda el menu en JPEG, solo mientras la app esta en primer plano.
//  - Sincroniza los dos telefonos:
//      telefono del juego abierto, sin T   -> la app al frente (adb am start)
//      T, o el telefono del juego cerrado  -> la app al fondo (mensaje kHide)
//      el usuario saca la app del frente   -> el juego muestra el telefono real
//      el usuario abre la app              -> el juego muestra su menu (si su telefono esta a la vista)
// Se incluye desde phone_link.cpp, dentro de su namespace: usa adb(), folder() y g_stop.
// Sus includes (wincodec.h, mutex, game_menu.h, menu_protocol.h, png.h) estan arriba en phone_link.cpp.
#pragma once

// El telefono enlazado, "-s SERIAL " para adb. Vacio: ninguno.
std::mutex g_phone_lock;
std::string g_phone_to;

std::string phone_to() {
    std::lock_guard lock(g_phone_lock);
    return g_phone_to;
}

// La version de la app instalada, 0: no esta.
int installed_app(const std::string &to) {
    std::string text;
    // Only an app of the person who uses the phone counts (not a copy in Dual Messenger).
    if (adb(to + "shell pm list packages --user current " + kAppPackage, &text) == 0 &&
        text.find(std::string("package:") + kAppPackage) == std::string::npos)
        return 0;
    if (adb(to + "shell dumpsys package " + kAppPackage, &text)) return 0;
    const size_t at = text.find("versionCode=");
    return at == std::string::npos ? 0 : std::atoi(text.c_str() + at + 12);
}

// What adb install said, for the player. Empty: it worked.
std::string install_problem(const std::string &text) {
    const auto has = [&](const char *part) { return text.find(part) != std::string::npos; };
    if (has("Success")) return "";
    if (has("INSTALL_FAILED_USER_RESTRICTED"))
        return "The phone blocks apps that come over USB or Wi-Fi debugging.\n"
               "  Xiaomi, Redmi, POCO: Developer options > turn on \"Install via USB\" (it needs a SIM card and a Mi account).\n"
               "  Other phones: look for a question on the phone, and allow it.";
    if (has("INSTALL_FAILED_ABORTED") || has("User rejected"))
        return "The install was declined on the phone. Look at the phone, and allow it.";
    if (has("INSTALL_FAILED_INSUFFICIENT_STORAGE")) return "The phone has no free space for the app. Free some space.";
    if (has("INSTALL_PARSE_FAILED") || has("INSTALL_FAILED_INVALID_APK"))
        return std::string(kAppFile) + " is damaged or is not an app for Android 11 or later. Copy it again.";
    if (has("INSTALL_FAILED_OLDER_SDK")) return "The app needs Android 11 or later.";
    std::string first = text.substr(0, text.find_first_of("\r\n"));
    return "adb says: " + (first.empty() ? std::string("nothing") : first);
}

bool install_app(const std::string &to, const std::string &apk, std::string &text) {
    // -r: keep its data, -d: also an older version, -t: also an app built with "Run" in Android Studio.
    // --user current: only for the person who uses the phone. Without it Android installs the app
    // for every user, also Samsung's Dual Messenger and Secure Folder (a second copy of the app).
    adb(to + "install -r -d -t -g --user current \"" + apk + "\"", &text);
    if (text.find("INSTALL_FAILED_UPDATE_INCOMPATIBLE") != std::string::npos || text.find("signatures do not match") != std::string::npos) {
        // Built on another PC: Android takes it only after the old one is gone.
        link_puts("  The app on the phone was built on another PC. Removing it first ...");
        adb(to + "uninstall " + kAppPackage);
        adb(to + "install -t -g --user current \"" + apk + "\"", &text);
    }
    return install_problem(text).empty();
}

// Takes our app away from the other users of the phone (Dual Messenger, Secure Folder, a work
// profile), where earlier versions installed it too. Only our app, only from the other users.
void remove_from_other_users(const std::string &to) {
    std::string current_text, users;
    if (adb(to + "shell am get-current-user", &current_text) || adb(to + "shell pm list users", &users)) return;
    const int current = std::atoi(current_text.c_str());
    // Lines like "UserInfo{95:DUAL_APP:20000030} running".
    for (size_t at = users.find("UserInfo{"); at != std::string::npos; at = users.find("UserInfo{", at + 1)) {
        const int user = std::atoi(users.c_str() + at + 9);
        if (user == current || user < 0) continue;
        const std::string id = std::to_string(user);
        std::string listed;
        adb(to + "shell pm list packages --user " + id + " " + kAppPackage, &listed);
        if (listed.find(std::string("package:") + kAppPackage) == std::string::npos) continue;
        std::string answer;
        adb(to + "shell pm uninstall --user " + id + " " + kAppPackage, &answer);
        link_printf("Vice-Versa app: removed the second copy from user %d of the phone (%s).\n", user,
                    answer.find("Success") != std::string::npos ? "done" : "it did not work");
    }
}

// Gives the app what it asks the player for, so nobody has to touch the phone: notifications,
// "Display over other apps", and no battery saving for it (Android otherwise stops its link
// when the phone sleeps). Asking again changes nothing.
void grant_app(const std::string &to) {
    const std::string pkg = kAppPackage;
    const std::string commands[] = {
        "shell pm grant " + pkg + " android.permission.POST_NOTIFICATIONS",
        "shell appops set " + pkg + " SYSTEM_ALERT_WINDOW allow",
        "shell dumpsys deviceidle whitelist +" + pkg,
        "shell cmd appops set " + pkg + " RUN_ANY_IN_BACKGROUND allow",
    };
    const char *names[] = {"notifications", "display over other apps", "no battery saving", "runs in the background"};
    std::string done, failed;
    for (size_t i = 0; i < 4; ++i) {
        std::string text;
        const bool ok = adb(to + commands[i], &text) == 0 && text.find("Exception") == std::string::npos &&
                        text.find("rror") == std::string::npos;
        std::string &list = ok ? done : failed;
        list += list.empty() ? "" : ", ";
        list += names[i];
    }
    link_printf("Vice-Versa app: given %s%s%s\n", done.empty() ? "nothing" : done.c_str(), failed.empty() ? "" : "; not given: ",
                failed.c_str());
}

// Call with a linked phone: installs or updates the app, and opens the way to this program.
void prepare_app(const std::string &to) {
    const std::string apk = folder() + kAppFile;
    const int version = installed_app(to);
    std::string text;
    if (version == kAppVersion) {
        link_printf("Vice-Versa app: up to date (version %d).\n", version);
    } else if (!exists(apk)) {
        link_printf(version ? "Vice-Versa app: version %d is on the phone, but this program needs version %d.\n"
                            : "Vice-Versa app: not on the phone%.0d (version %d is needed).\n",
                    version, kAppVersion);
        link_printf("  Put %s in this folder, and start this program again.\n", kAppFile);
    } else {
        link_printf(version ? "Vice-Versa app: updating from version %d to %d ...\n" : "Vice-Versa app: installing version %.0d%d ...\n",
                    version, kAppVersion);
        if (install_app(to, apk, text)) {
            const int now = installed_app(to);
            link_printf(now == kAppVersion ? "Vice-Versa app: ready (version %d).\n"
                                           : "Vice-Versa app: installed, but it is version %d, not %d. Is the right file in this folder?\n",
                        now, kAppVersion);
        } else {
            link_printf("Vice-Versa app: not installed.\n  %s\n", install_problem(text).c_str());
        }
    }
    if (installed_app(to)) {
        remove_from_other_users(to);  // never the last copy
        grant_app(to);
    }
    const std::string port = "tcp:" + std::to_string(kMenuPort);
    if (adb(to + "reverse " + port + " " + port, &text)) link_printf("Cannot open the way for the phone menu app:\n%s\n", text.c_str());
    std::lock_guard lock(g_phone_lock);
    g_phone_to = to;
}

void forget_app(const std::string &to) {
    {
        std::lock_guard lock(g_phone_lock);
        g_phone_to.clear();
    }
    adb(to + "reverse --remove tcp:" + std::to_string(kMenuPort));
}

// --- JPEG con el codificador de Windows ---------------------------------------------------

struct Jpeg {
    IWICImagingFactory *factory = nullptr;
    std::vector<uint8_t> bgr;

    bool encode(const uint8_t *rgba, std::vector<uint8_t> &out) {
        if (!factory && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))))
            return false;
        bgr.resize(size_t(kPictureW) * kPictureH * 3);
        for (size_t i = 0, o = 0; i < kPictureBytes; i += 4, o += 3) bgr[o] = rgba[i + 2], bgr[o + 1] = rgba[i + 1], bgr[o + 2] = rgba[i];
        IStream *stream = nullptr;
        IWICBitmapEncoder *encoder = nullptr;
        IWICBitmapFrameEncode *frame = nullptr;
        IPropertyBag2 *options = nullptr;
        bool ok = SUCCEEDED(CreateStreamOnHGlobal(nullptr, TRUE, &stream)) &&
                  SUCCEEDED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder)) &&
                  SUCCEEDED(encoder->Initialize(stream, WICBitmapEncoderNoCache)) &&
                  SUCCEEDED(encoder->CreateNewFrame(&frame, &options));
        if (ok) {
            PROPBAG2 name{};
            name.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT quality;
            VariantInit(&quality);
            quality.vt = VT_R4, quality.fltVal = 0.85f;
            options->Write(1, &name, &quality);
            WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
            ok = SUCCEEDED(frame->Initialize(options)) && SUCCEEDED(frame->SetSize(kPictureW, kPictureH)) &&
                 SUCCEEDED(frame->SetPixelFormat(&format)) && format == GUID_WICPixelFormat24bppBGR &&
                 SUCCEEDED(frame->WritePixels(kPictureH, kPictureW * 3, UINT(bgr.size()), bgr.data())) &&
                 SUCCEEDED(frame->Commit()) && SUCCEEDED(encoder->Commit());
        }
        if (ok) {
            HGLOBAL memory = nullptr;
            ok = SUCCEEDED(GetHGlobalFromStream(stream, &memory));
            STATSTG stat{};
            ok = ok && SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME));
            if (ok) {
                const auto *data = static_cast<const uint8_t *>(GlobalLock(memory));
                out.assign(data, data + stat.cbSize.QuadPart);
                GlobalUnlock(memory);
            }
        }
        if (options) options->Release();
        if (frame) frame->Release();
        if (encoder) encoder->Release();
        if (stream) stream->Release();
        return ok;
    }
};

// --- la conexion con la app ----------------------------------------------------------------

std::atomic<SOCKET> g_app{INVALID_SOCKET};
GameMenu *g_menu = nullptr;           // para que read_app deje los botones
std::atomic<uint64_t> g_app_started_at{0};  // when this program last asked the phone to open the app
std::atomic<int> g_app_front{0};      // la app dijo que esta en primer plano
std::atomic<int> g_app_left{0};       // veces que el usuario la saco del frente
std::atomic<int> g_app_opened{0};     // veces que el usuario la abrio
std::mutex g_app_send;

bool send_message(SOCKET s, uint8_t type, const uint8_t *data, uint32_t size) {
    std::lock_guard lock(g_app_send);
    const uint8_t head[5] = {type, uint8_t(size >> 24), uint8_t(size >> 16), uint8_t(size >> 8), uint8_t(size)};
    const auto all = [s](const uint8_t *p, size_t n) {
        while (n) {
            const int sent = send(s, reinterpret_cast<const char *>(p), int(std::min<size_t>(n, 1 << 20)), 0);
            if (sent <= 0) return false;
            p += sent, n -= size_t(sent);
        }
        return true;
    };
    return all(head, 5) && all(data, size);
}

// --- the game's calls and notifications for the app ----------------------------------------

std::atomic<uint32_t> g_app_protocol{0};  // what the app said in HELLO

struct Out {
    std::vector<uint8_t> b;
    Out &u8(uint32_t v) { return b.push_back(uint8_t(v)), *this; }
    Out &u16(uint32_t v) { return u8(v >> 8).u8(v); }
    Out &u32(uint32_t v) { return u16(v >> 16).u16(v); }
    Out &u64(uint64_t v) { return u32(uint32_t(v >> 32)).u32(uint32_t(v)); }
    Out &text(const char *t) {
        const size_t n = std::min<size_t>(std::strlen(t), 1000);
        u16(uint32_t(n));
        b.insert(b.end(), t, t + n);
        return *this;
    }
};

// What the app was last told, to tell it only what changed.
struct Told {
    uint32_t call_state = 0xFFFFFFFF;
    std::string caller, status;
    std::vector<uint32_t> notices;  // uids the app has
    // The ringtone tells of a call before its screen is up (the player has not taken the phone yet).
    bool ring_was = false;
    uint64_t ring_since = 0;
    bool ring_used = false;      // this ring already had its call screen: when that ends, the call ended
    uint64_t ended_since = 0;    // the call screen went away: "ended" waits, answering makes it again
    uint32_t ring_cue_count = 0; // the game's ringtones made, already told
    uint32_t preview_count = 0;  // ringtones tried in Settings, already told
    uint64_t call_icon = 0;
    std::vector<uint64_t> icons; // the game's pictures the app has (or that the store has not)
    bool ringtones_listed = false;
};

// The ringtones the app asked for (read_app puts them, the events loop sends them).
std::mutex g_need_lock;
std::vector<uint32_t> g_need;

// Every 100 ms: a call that starts, changes or ends, a notification that comes or goes.
// The game's picture `id` goes to the app once. False only if the link broke.
// A picture the store does not have (or does not read) is not asked again.
bool send_icon(SOCKET app, uint64_t id, Told &told) {
    if (!id || g_app_protocol < kIconProtocol || !game_icons_ready()) return true;
    if (std::find(told.icons.begin(), told.icons.end(), id) != told.icons.end()) return true;
    told.icons.push_back(id);
    std::vector<uint8_t> png;
    if (!game_icon_png(id, png)) return true;
    Out m;
    m.u64(id);
    m.b.insert(m.b.end(), png.begin(), png.end());
    if (!send_message(app, kIcon, m.b.data(), uint32_t(m.b.size()))) return false;
    link_printf("Vice-Versa app: the game's picture %016llx (%zu KB)\n", static_cast<unsigned long long>(id), (png.size() + 1023) / 1024);
    return true;
}

void send_phone_events(SOCKET app, Told &told) {
    PhoneState st;
    phone_state_snapshot(st);
    if (st.magic != kStateMagic) return;
    // The game's ringtones: the list once (the app asks for what it lacks), then the files it asked
    // for, and which one the game made: the call that comes next rings with it.
    if (g_app_protocol >= kRingtoneProtocol) {
        std::vector<RingtoneFile> files;
        if (!told.ringtones_listed && ringtone_files(files)) {
            Out m;
            m.u16(uint32_t(files.size()));
            for (const RingtoneFile &f : files) m.u32(f.cue).u32(f.sum).u32(uint32_t(f.ogg.size()));
            if (!send_message(app, kRingtoneList, m.b.data(), uint32_t(m.b.size()))) return;
            told.ringtones_listed = true;
        }
        std::vector<uint32_t> need;
        {
            std::lock_guard lock(g_need_lock);
            need.swap(g_need);
        }
        if (!need.empty() && ringtone_files(files)) {
            for (const RingtoneFile &f : files) {
                if (std::find(need.begin(), need.end(), f.cue) == need.end()) continue;
                Out m;
                m.u32(f.cue).u32(f.sum);
                m.b.insert(m.b.end(), f.ogg.begin(), f.ogg.end());
                if (!send_message(app, kRingtone, m.b.data(), uint32_t(m.b.size()))) return;
            }
            link_printf("Vice-Versa app: sent %zu of the game's ringtones\n", need.size());
        }
        if (st.ring_cue_count != told.ring_cue_count) {
            told.ring_cue_count = st.ring_cue_count;
            Out m;
            m.u32(st.ring_cue);
            if (!send_message(app, kRingtonePlay, m.b.data(), uint32_t(m.b.size()))) return;
            link_printf("Vice-Versa app: the next call rings with the game's ringtone %08x\n", st.ring_cue);
        }
        if (st.preview_count != told.preview_count) {
            told.preview_count = st.preview_count;
            Out m;
            m.u32(st.preview_cue);
            if (!send_message(app, kRingtonePreview, m.b.data(), uint32_t(m.b.size()))) return;
            if (st.preview_cue) link_printf("Vice-Versa app: plays the ringtone %08x tried in Settings\n", st.preview_cue);
            else link_printf("Vice-Versa app: stops the ringtone tried in Settings\n");
        }
    }
    const uint64_t t = GetTickCount64();
    const bool ring = st.ringtone != 0;
    if (ring && !told.ring_was) told.ring_since = t, told.ring_used = false;
    told.ring_was = ring;
    if (st.call_state) told.ring_used = true;
    uint32_t state = st.call_state;
    std::string caller = st.caller, status = st.status;
    if (!state && ring && !told.ring_used && t - told.ring_since < 60000) state = kCallRinging;  // before its screen
    // Answering closes the ringing screen and opens the call: "ended" waits 1.5 s for that.
    if (!state && told.call_state && told.call_state != 0xFFFFFFFF) {
        if (!told.ended_since) told.ended_since = t;
        if (t - told.ended_since < 1500) return;
    } else {
        told.ended_since = 0;
    }
    const uint64_t call_icon = state ? st.caller_icon : 0;
    if (state != told.call_state || (state && (caller != told.caller || status != told.status || call_icon != told.call_icon))) {
        if (!send_icon(app, call_icon, told)) return;
        Out m;
        m.u8(state).text(state ? caller.c_str() : "").text(state ? status.c_str() : "");
        if (g_app_protocol >= kIconProtocol) m.u64(call_icon);
        if (!send_message(app, kCall, m.b.data(), uint32_t(m.b.size()))) return;
        if (state != told.call_state)
            link_printf("Vice-Versa app: call %s%s\n", state == kCallRinging ? "ringing" : state == kCallConnected ? "connected" : "ended",
                        state == kCallRinging && !st.call_state ? " (the game's ringtone, before its call screen)" : "");
        told.call_state = state, told.caller = caller, told.status = status, told.call_icon = call_icon;
    }
    std::vector<uint32_t> now;
    const uint32_t count = std::min<uint32_t>(st.notice_count, kMaxNotices);
    for (uint32_t i = 0; i < count; ++i) {
        const Notice &n = st.notices[i];
        if (!n.uid || !n.body[0]) continue;  // not read yet
        if (n.header_type == 1) continue;      // the game's note of a call: the call itself goes as kCall
        now.push_back(n.uid);
        if (std::find(told.notices.begin(), told.notices.end(), n.uid) != told.notices.end()) continue;
        if (!send_icon(app, n.app_icon, told) || !send_icon(app, n.contact_icon, told)) return;
        Out m;
        m.u32(n.uid).text(n.header).text(n.body);
        if (g_app_protocol >= kIconProtocol) m.u64(n.app_icon).u64(n.contact_icon);
        if (!send_message(app, kNotice, m.b.data(), uint32_t(m.b.size()))) return;
        link_printf("Vice-Versa app: notification %08x\n", n.uid);
    }
    for (const uint32_t uid : told.notices)
        if (std::find(now.begin(), now.end(), uid) == now.end()) {
            Out m;
            m.u32(uid);
            send_message(app, kNoticeGone, m.b.data(), uint32_t(m.b.size()));
        }
    told.notices = now;
}

// Lee lo que dice la app, hasta que se desconecta.
void read_app(SOCKET s) {
    uint8_t head[5], body[256];
    while (receive(s, head, 5)) {
        const uint32_t size = be32(head + 1);
        if (size > sizeof body || !receive(s, body, size)) break;
        if (head[0] == kHello && size >= 4) {
            g_app_protocol = be32(body);
            link_printf("Phone menu app connected (protocol %u).\n", be32(body));
        } else if (head[0] == kForeground && size >= 2) {
            g_app_front = body[0];
            if (body[1]) ++(body[0] ? g_app_opened : g_app_left);
        } else if (head[0] == kRingtoneNeed && size >= 2) {
            const uint32_t n = std::min<uint32_t>((uint32_t(body[0]) << 8 | body[1]), (size - 2) / 4);
            std::lock_guard lock(g_need_lock);
            for (uint32_t i = 0; i < n; ++i) g_need.push_back(be32(body + 2 + 4 * i));
        } else if (head[0] == kButton && size >= 1 && g_menu) {
            if (body[0] > 0 && body[0] < kMenuButtons) {
                g_menu->buttons.put(body[0]);  // el add-on decide si lo pulsa
                link_printf("Vice-Versa app: button %s\n", kMenuButtonNames[body[0]]);
            }
        }
    }
    SOCKET expected = s;
    if (g_app.compare_exchange_strong(expected, INVALID_SOCKET)) {
        g_app_front = 0;
        link_puts("Phone menu app disconnected.");
    }
    closesocket(s);
}

bool g_open_waits = false;  // the app was asked to open itself: adb opens it if it does not

void adb_start_app(const std::string &to) {
    std::thread([to] { adb(to + "shell am start -n " + kAppActivity + " --ez fromGame true"); }).detach();
}

// True: se pidio. Sin telefono enlazado, no.
// An app that can opens itself (it has "Display over other apps"); adb is the way back.
bool start_app(SOCKET app) {
    const std::string to = phone_to();
    if (!to.empty()) g_app_started_at = GetTickCount64();
    if (to.empty()) return false;
    if (app != INVALID_SOCKET && g_app_protocol >= kOpenProtocol && send_message(app, kOpen, nullptr, 0)) {
        g_open_waits = true;
        return true;
    }
    adb_start_app(to);
    return true;
}

// El hilo del puente. Con `save`, guarda la primera imagen del menu en menu-juego.png.
void menu_bridge(bool save) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    GameMenu *const menu = open_menu();
    if (!menu) return void(link_puts("Cannot open the shared memory of the game's phone menu."));
    g_menu = menu;
    // No heredable: el link lanza adb muchas veces, y el servidor de adb se quedaba con el
    // puerto abierto aunque el link ya se hubiera cerrado.
    const SOCKET listener = WSASocketW(AF_INET, SOCK_STREAM, IPPROTO_TCP, nullptr, 0, WSA_FLAG_OVERLAPPED | WSA_FLAG_NO_HANDLE_INHERIT);
    const BOOL only = TRUE;
    setsockopt(listener, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char *>(&only), sizeof only);
    sockaddr_in at{AF_INET, htons(u_short(kMenuPort))};
    at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(listener, reinterpret_cast<sockaddr *>(&at), sizeof at) || listen(listener, 2))
        return void(link_printf("Port %d is in use by another program: the phone menu app cannot connect.\n"
                                "If adb keeps it from an earlier run: close this program, run \"adb kill-server\", and start it again.\n", kMenuPort));

    Jpeg jpeg;
    std::vector<uint8_t> picture(kPictureBytes), coded;
    uint32_t seen = 0, received = 0, sent = 0;
    bool visible = false, android = false, want = false, have = false, saved = false;
    bool started = false;  // la app ya se trajo (o ya estaba) al frente desde que el juego muestra su menu
    int left = 0, opened = 0, front_before = 0;
    uint8_t state_sent[2] = {2, 2};
    Told told;
    uint64_t events_at = 0;
    uint64_t app_missing_since = 0, service_tried = 0;  // the app is not connected: start its service
    for (uint64_t since = GetTickCount64(); !g_stop;) {
        // Una app nueva reemplaza a la anterior.
        fd_set ready;
        FD_ZERO(&ready);
        FD_SET(listener, &ready);
        const timeval wait{0, 5000};
        if (select(0, &ready, nullptr, nullptr, &wait) > 0) {
            const SOCKET s = accept(listener, nullptr, nullptr);
            if (s != INVALID_SOCKET) {
                SetHandleInformation(reinterpret_cast<HANDLE>(s), HANDLE_FLAG_INHERIT, 0);  // tampoco para adb
                const BOOL yes = TRUE;
                setsockopt(s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char *>(&yes), sizeof yes);
                if (const SOCKET old = g_app.exchange(s); old != INVALID_SOCKET) shutdown(old, SD_BOTH);
                g_app_protocol = 0;
                told = Told{};  // a new app: tell it everything again
                {
                    std::lock_guard lock(g_need_lock);
                    g_need.clear();
                }
                g_app_front = 0;
                state_sent[0] = 2;  // decirle el estado otra vez
                std::thread(read_app, s).detach();
            }
        }

        const bool live = menu->live();
        const bool v = live && menu->visible, a = live && menu->android;
        if (v != visible || a != android)
            link_printf("Game's phone: %s\n", !v ? "closed" : a ? "open, it shows your real phone (T)" : "open, it shows its own menu");
        visible = v, android = a;
        const SOCKET app = g_app;
        // No app connected while a phone is linked (Android ended it, or it never ran): its
        // service starts it in the background, so the game's calls and messages reach it.
        if (const uint64_t t = GetTickCount64(); app != INVALID_SOCKET || phone_to().empty()) {
            app_missing_since = 0;
        } else if (!app_missing_since) {
            app_missing_since = t;
        } else if (t - app_missing_since > 5000 && t - service_tried > 30000) {
            service_tried = t;
            const std::string to = phone_to();
            std::thread([to] {
                std::string text;
                adb(to + "shell am start-foreground-service -n " + kAppService, &text);
                link_printf("Phone menu app not connected: starting it in the background (%s).\n",
                            text.find("Error") == std::string::npos ? "asked" : "it did not work");
            }).detach();
        }
        if (const uint64_t t = GetTickCount64(); app != INVALID_SOCKET && g_app_protocol >= kMenuProtocol && t >= events_at) {
            events_at = t + 100;
            send_phone_events(app, told);
        }
        const int front = g_app_front;
        const bool came_front = front && !front_before;
        front_before = front;

        // El usuario movio la app: el juego la sigue, si su telefono esta a la vista.
        if (const int l = g_app_left; l != left) {
            left = l;
            if (visible && !android) menu->request = 1, link_puts("The phone menu app was left on the phone: the game shows your real phone.");
        }
        if (const int o = g_app_opened; o != opened) {
            opened = o;
            if (visible && android) menu->request = 2, link_puts("The phone menu app was opened on the phone: the game shows its own menu.");
        }
        // The app came to the front, and this program did not ask for it just now: the player
        // opened it. (Not only by the app's own "by the player" mark, which can be wrong.)
        if (came_front && visible && android && menu->request.load() != 2 && GetTickCount64() - g_app_started_at > 3000) {
            menu->request = 2;
            link_puts("The phone menu app came to the front on the phone: the game shows its own menu.");
        }

        // El juego cambio: la app lo sigue.
        const bool now_want = visible && !android;
        // Una sola vez por cada apertura del menu: si despues el usuario la cierra, no vuelve.
        // Tambien si el telefono se enlazo con el menu del juego ya abierto.
        if (!now_want) started = false;
        else if (front) started = true;
        else if (!started) started = start_app(app);
        if (g_open_waits && (!now_want || front)) {
            g_open_waits = false;
        } else if (g_open_waits && GetTickCount64() - g_app_started_at > 2000) {
            g_open_waits = false;
            link_puts("The phone menu app did not open by itself (is \"Display over other apps\" allowed for it?): opening it with adb.");
            if (const std::string to = phone_to(); !to.empty()) adb_start_app(to);
        }
        if (!now_want && want && front && app != INVALID_SOCKET) send_message(app, kHide, nullptr, 0);
        want = now_want;

        if (app != INVALID_SOCKET && (state_sent[0] != uint8_t(v) || state_sent[1] != uint8_t(a))) {
            const uint8_t state[2] = {uint8_t(v), uint8_t(a)};
            if (send_message(app, kState, state, 2)) state_sent[0] = v, state_sent[1] = a;
        }

        // Las imagenes. Al volver al frente, la app recibe otra vez la ultima.
        if (menu->read(seen, picture.data(), size_t(kPictureW) * 4)) {
            ++received, have = true;
            if (save && !saved) {
                saved = true;
                const std::string path = folder() + "game-menu.png";
                link_printf("Game's phone menu: %s %s\n", write_png(path, kPictureW, kPictureH, picture.data()) ? "saved to" : "could NOT be saved to", path.c_str());
            }
            if (front && app != INVALID_SOCKET && jpeg.encode(picture.data(), coded) &&
                send_message(app, kFrame, coded.data(), uint32_t(coded.size())))
                ++sent;
        } else if (came_front && have && app != INVALID_SOCKET && jpeg.encode(picture.data(), coded)) {
            send_message(app, kFrame, coded.data(), uint32_t(coded.size()));
        }

        if (const uint64_t now = GetTickCount64(); now - since >= 5000) {
            if (received)
                link_printf("Game's phone menu: %.0f pictures per second, %.0f to the app (%zu KB each)\n", double(received) * 1000 / double(now - since),
                            double(sent) * 1000 / double(now - since), coded.size() / 1024);
            received = sent = 0, since = now;
        }
    }
    closesocket(listener);
}
