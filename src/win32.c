/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 EduardoVibe */
/* RD5340 - native Windows front end (Win32/GDI, no dependencies) */
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <stdio.h>
#include "win_audio.h"

#define SAVE_SIZE 0x800000u /* S71PL064: 8 MB */
#define SC 2
#define LW (128 * SC)
#define PHONE_W 320
#define PANEL_W 310
#define W (PHONE_W + PANEL_W)
#define H 600
#define LX ((PHONE_W - LW) / 2)
#define LY 18

typedef struct {
    int x, y, w, h, code;
    const WCHAR *t;
} btn;
static const btn B[] = {{14, 292, 86, 34, 0x09, L"Left soft"},  {220, 292, 86, 34, 0x0a, L"Right soft"},
                        {125, 284, 70, 30, 0x8d, L"▲"},         {107, 318, 50, 30, 0x8f, L"◄"},
                        {163, 318, 50, 30, 0x90, L"►"},         {125, 352, 70, 30, 0x8e, L"▼"},
                        {14, 334, 86, 44, 0x50, L"Send"},       {220, 334, 86, 44, 0x51, L"End"},
                        {14, 390, 142, 30, 0x52, L"C (clear)"}, {164, 390, 142, 30, 0x95, L"OK/R World"},
                        {14, 428, 92, 36, '1', L"1"},           {114, 428, 92, 36, '2', L"2 abc"},
                        {214, 428, 92, 36, '3', L"3 def"},      {14, 470, 92, 36, '4', L"4 ghi"},
                        {114, 470, 92, 36, '5', L"5 jkl"},      {214, 470, 92, 36, '6', L"6 mno"},
                        {14, 512, 92, 36, '7', L"7 pqrs"},      {114, 512, 92, 36, '8', L"8 tuv"},
                        {214, 512, 92, 36, '9', L"9 wxyz"},     {14, 554, 92, 36, 0x2a, L"*"},
                        {114, 554, 92, 36, '0', L"0 +"},        {214, 554, 92, 36, 0x23, L"#"}};
#define NB (int)(sizeof B / sizeof *B)

/* ---- Simulation panel ---- */
enum {
    ID_LEVEL = 100,
    ID_LEVEL_TEXT,
    ID_CHARGER,
    ID_DRAIN,
    ID_SERVICE,
    ID_BARS,
    ID_BARS_TEXT,
    ID_NUMBER,
    ID_CALL,
    ID_HANGUP,
    ID_ANSWER,
    ID_STATE,
    ID_TEXT,
    ID_SEND,
    ID_LOG,
    ID_MUTE,
    ID_VOLUME,
    ID_LAST
};
typedef struct {
    const WCHAR *cls, *text;
    DWORD style;
    int x, y, w, h, id;
} ctl;
#define TICKS (WS_TABSTOP | TBS_HORZ | TBS_NOTICKS)
#define COMBO (WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL)
static const ctl C[] = {
    {L"STATIC", L"", 0, 20, 24, 90, 20, ID_LEVEL_TEXT},
    {TRACKBAR_CLASSW, L"Battery level", TICKS, 106, 20, 188, 26, ID_LEVEL},
    {L"BUTTON", L"Charger connected", WS_TABSTOP | BS_AUTOCHECKBOX, 20, 46, 200, 22, ID_CHARGER},
    {L"STATIC", L"Battery use", 0, 20, 73, 84, 20, 0},
    {L"COMBOBOX", L"", COMBO, 108, 69, 182, 200, ID_DRAIN},

    {L"BUTTON", L"In service area", WS_TABSTOP | BS_AUTOCHECKBOX, 20, 124, 200, 22, ID_SERVICE},
    {L"STATIC", L"", 0, 20, 152, 90, 20, ID_BARS_TEXT},
    {TRACKBAR_CLASSW, L"Signal", TICKS, 106, 148, 188, 26, ID_BARS},

    {L"STATIC", L"Number", 0, 20, 208, 70, 20, 0},
    {L"EDIT", L"9876543210", WS_TABSTOP | WS_BORDER | ES_AUTOHSCROLL, 108, 204, 182, 24, ID_NUMBER},
    {L"BUTTON", L"Call the phone", WS_TABSTOP, 20, 234, 132, 28, ID_CALL},
    {L"BUTTON", L"Hang up", WS_TABSTOP, 158, 234, 132, 28, ID_HANGUP},
    {L"STATIC", L"Phone idle", SS_ENDELLIPSIS, 20, 268, 270, 20, ID_STATE},
    {L"STATIC", L"When dialling", 0, 20, 295, 86, 20, 0},
    {L"COMBOBOX", L"", COMBO, 108, 291, 182, 200, ID_ANSWER},
    {L"EDIT", L"Hello from the emulator!",
     WS_TABSTOP | WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_AUTOVSCROLL, 20, 324, 270, 52, ID_TEXT},
    {L"BUTTON", L"Send message to the phone", WS_TABSTOP, 20, 382, 270, 28, ID_SEND},
    {L"STATIC", L"Messages sent by the phone", 0, 20, 418, 270, 18, 0},
    {L"EDIT", L"", WS_BORDER | WS_VSCROLL | ES_MULTILINE | ES_READONLY, 20, 438, 270, 72, ID_LOG},

    {L"BUTTON", L"On", WS_TABSTOP | BS_AUTOCHECKBOX, 20, 544, 60, 22, ID_MUTE},
    {TRACKBAR_CLASSW, L"Volume", TICKS, 106, 542, 188, 26, ID_VOLUME},
};
/* Group frames are drawn by the window itself: group box controls would hide what is behind them */
static const struct {
    int y, h;
    const WCHAR *t;
} GROUP[] = {
    {4, 98, L"Battery"}, {106, 74, L"Network"}, {184, 336, L"Calls and messages"}, {524, 68, L"Sound"}};
static const double DRAIN[] = {0, 1, 60, 600};
static const WCHAR *const DRAIN_TEXT[] = {L"Off (fixed level)", L"Real time", L"60 times faster",
                                          L"600 times faster"};
static const WCHAR *const ANSWER_TEXT[] = {L"Someone answers", L"Nobody answers", L"Line is busy"};

static msm *m;
static bool running, off, sizing;
static int held = -1;
static u8 kd[256];
static WCHAR savep[MAX_PATH];
static u32 px[128 * 128];
static HFONT font_keys, font_panel;
static HWND hw, panel[ID_LAST];
static int sound_found;
static bool dragging_level;

static int vk(WPARAM k) {
    if (k >= '0' && k <= '9')
        return (int)k;
    if (k >= VK_NUMPAD0 && k <= VK_NUMPAD9)
        return (int)(k - VK_NUMPAD0 + '0');
    switch (k) {
    case VK_UP: return 0x8d;
    case VK_DOWN: return 0x8e;
    case VK_LEFT: return 0x8f;
    case VK_RIGHT: return 0x90;
    case VK_RETURN:
    case VK_F1: return 0x09;
    case VK_F2: return 0x0a;
    case VK_F3: return 0x50;
    case VK_ESCAPE:
    case VK_F4: return 0x51;
    case VK_BACK: return 0x52;
    case VK_F6: return 0x95;
    case VK_MULTIPLY: return 0x2a;
    case VK_DIVIDE: return 0x23;
    }
    return 0;
}

/* ---- Files ---- */
static bool readf(const WCHAR *p) {
    FILE *f = _wfopen(p, L"rb");
    if (!f)
        return false;
    memset(m->flash, 0xff, FLASH_SIZE);
    m->flash_img = (u32)fread(m->flash, 1, SAVE_SIZE, f);
    fclose(f);
    if (m->flash_img >= 0x400000 && !memcmp(m->flash + 0x20, "QCOM", 4) &&
        !memcmp(m->flash + 0x50, "5340", 4))
        return true;
    m->flash_img = 0;
    return false;
}
static void save(void) {
    if (!running || !m->flash_writes)
        return;
    WCHAR t[MAX_PATH + 8];
    wsprintfW(t, L"%s.tmp", savep);
    FILE *f = _wfopen(t, L"wb");
    if (!f) {
        m->flash_writes = 0;
        MessageBoxW(hw, L"Could not write rd5340_flash.bin to this folder.", L"RD5340", MB_ICONWARNING);
        return;
    }
    size_t n = fwrite(m->flash, 1, SAVE_SIZE, f);
    if (fclose(f) == 0 && n == SAVE_SIZE)
        MoveFileExW(t, savep, MOVEFILE_REPLACE_EXISTING);
    m->flash_writes = 0;
}

/* ---- Phone ---- */
static bool bootkey;
static void sync_clock(void) {
    SYSTEMTIME t;
    GetLocalTime(&t);
    hle_set_clock(m, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}
static void power_on(void) {
    msm_power_cycle(m);
    sync_clock();
    msm_power_key(m, true);
    bootkey = true;
    off = false;
    running = true;
}
static void press(int c, bool d) {
    if (!running)
        return;
    if (off) {
        if (d && c == 0x51)
            power_on();
        return;
    }
    if (c == 0x51 && bootkey)
        return;
    msm_key(m, c, d);
}

/* ---- Panel ---- */
static void label(int id, const WCHAR *t) {
    WCHAR old[200];
    GetWindowTextW(panel[id], old, 200);
    if (wcscmp(old, t))
        SetWindowTextW(panel[id], t);
}
static int slider(int id) { return (int)SendMessageW(panel[id], TBM_GETPOS, 0, 0); }
static bool checked(int id) { return SendMessageW(panel[id], BM_GETCHECK, 0, 0) == BST_CHECKED; }

static void refresh_panel(void) {
    WCHAR t[200];
    if (!m->hle) {
        label(ID_STATE, L"Simulation needs RD534F11.bin");
        return;
    }
    const sim_settings *s = &m->hle->set;
    int level = (int)(s->battery + 0.5);
    if (!dragging_level && slider(ID_LEVEL) != level)
        SendMessageW(panel[ID_LEVEL], TBM_SETPOS, TRUE, level);
    wsprintfW(t, L"Level: %d%%", level);
    label(ID_LEVEL_TEXT, t);
    wsprintfW(t, s->service ? L"Signal: %d of 5" : L"No signal", s->bars);
    label(ID_BARS_TEXT, t);
    static const WCHAR *const state[] = {L"Phone idle", L"Phone is dialling %S", L"Phone is ringing: %S",
                                         L"In a call with %S"};
    wsprintfW(t, off ? L"Phone is off" : state[hle_call_state(m)], m->hle->number);
    label(ID_STATE, t);
    bool idle = hle_call_state(m) == CALL_IDLE;
    EnableWindow(panel[ID_CALL], idle && !off && s->service);
    EnableWindow(panel[ID_HANGUP], !idle && !off);
    EnableWindow(panel[ID_SEND], !off && s->service);
    EnableWindow(panel[ID_BARS], s->service);
}
static void make_panel(void) {
    for (int i = 0; i < (int)(sizeof C / sizeof *C); i++) {
        const ctl *c = &C[i];
        HWND w = CreateWindowW(c->cls, c->text, WS_CHILD | WS_VISIBLE | c->style, PHONE_W + c->x, c->y, c->w,
                               c->h, hw, (HMENU)(INT_PTR)c->id, 0, 0);
        SendMessageW(w, WM_SETFONT, (WPARAM)font_panel, TRUE);
        if (c->id)
            panel[c->id] = w;
    }
    for (int i = 0; i < 4; i++)
        SendMessageW(panel[ID_DRAIN], CB_ADDSTRING, 0, (LPARAM)DRAIN_TEXT[i]);
    for (int i = 0; i < 3; i++)
        SendMessageW(panel[ID_ANSWER], CB_ADDSTRING, 0, (LPARAM)ANSWER_TEXT[i]);
    SendMessageW(panel[ID_DRAIN], CB_SETCURSEL, 1, 0);
    SendMessageW(panel[ID_ANSWER], CB_SETCURSEL, 0, 0);
    SendMessageW(panel[ID_LEVEL], TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendMessageW(panel[ID_BARS], TBM_SETRANGE, TRUE, MAKELPARAM(0, 5));
    SendMessageW(panel[ID_VOLUME], TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendMessageW(panel[ID_VOLUME], TBM_SETPOS, TRUE, 70);
    SendMessageW(panel[ID_NUMBER], EM_SETLIMITTEXT, 32, 0);
    SendMessageW(panel[ID_TEXT], EM_SETLIMITTEXT, 160, 0);
    SendMessageW(panel[ID_MUTE], BM_SETCHECK, sound_found ? BST_CHECKED : BST_UNCHECKED, 0);
    if (!(sound_found & AUDIO_MIDI)) {
        const WCHAR *t = sound_found ? L"Beeps only: no MIDI synthesizer found" : L"No sound device found";
        HWND w = CreateWindowW(L"STATIC", t, WS_CHILD | WS_VISIBLE, PHONE_W + 20, 568, 270, 18, hw, 0, 0, 0);
        SendMessageW(w, WM_SETFONT, (WPARAM)font_panel, TRUE);
    }
    if (m->hle) {
        SendMessageW(panel[ID_SERVICE], BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(panel[ID_BARS], TBM_SETPOS, TRUE, m->hle->set.bars);
    } else
        for (int i = ID_LEVEL; i < ID_LAST; i++)
            EnableWindow(panel[i], i == ID_STATE);
}
static void refused(const WCHAR *why) { MessageBoxW(hw, why, L"RD5340", MB_ICONINFORMATION); }

static void panel_command(int id, int code) {
    if (!m->hle)
        return;
    sim_settings *s = &m->hle->set;
    WCHAR w[400];
    char num[40] = "", text[400] = "";
    switch (id) {
    case ID_CHARGER: s->charger = checked(id); break;
    case ID_SERVICE: s->service = checked(id); break;
    case ID_DRAIN:
        if (code == CBN_SELCHANGE)
            s->drain = DRAIN[SendMessageW(panel[id], CB_GETCURSEL, 0, 0) & 3];
        break;
    case ID_ANSWER:
        if (code == CBN_SELCHANGE)
            s->answer = (int)SendMessageW(panel[id], CB_GETCURSEL, 0, 0);
        break;
    case ID_MUTE: audio_volume(checked(id) ? slider(ID_VOLUME) : 0); break;
    case ID_CALL:
    case ID_SEND:
        GetWindowTextW(panel[ID_NUMBER], w, 40);
        WideCharToMultiByte(CP_UTF8, 0, w, -1, num, sizeof num, 0, 0);
        if (id == ID_CALL) {
            if (!hle_call_in(m, num))
                refused(L"The phone cannot take a call right now. Wait until it has started.");
        } else {
            GetWindowTextW(panel[ID_TEXT], w, 400);
            int n = 0;
            for (int i = 0; w[i] && n < 399; i++)
                if (w[i] != L'\r')
                    text[n++] = w[i] < 127 ? (char)w[i] : '?';
            if (!hle_sms_in(m, num, text))
                refused(L"The message was not sent. It needs a number and some text, and the phone must have "
                        L"started.");
        }
        break;
    case ID_HANGUP: hle_hang_up(m); break;
    }
    bool stays = id == ID_NUMBER || id == ID_TEXT || id == ID_LOG || code == CBN_DROPDOWN;
    if (!stays && GetFocus() != hw && (code == BN_CLICKED || code == CBN_SELENDOK || code == CBN_CLOSEUP))
        SetFocus(hw); /* the keyboard belongs to the phone */
}
static void panel_slider(HWND w, int code) {
    if (m->hle && w == panel[ID_LEVEL]) {
        dragging_level = code == TB_THUMBTRACK;
        m->hle->set.battery = slider(ID_LEVEL);
    } else if (m->hle && w == panel[ID_BARS])
        m->hle->set.bars = slider(ID_BARS);
    else if (w == panel[ID_VOLUME])
        audio_volume(checked(ID_MUTE) ? slider(ID_VOLUME) : 0);
    if (code == TB_ENDTRACK) {
        dragging_level = false;
        SetFocus(hw);
    }
}

/* ---- Drawing ---- */
static void paint(HDC dc) {
    int lights = m->hle && running && !off ? hle_lights(m) : 0;
    bool lit = lights & LIGHT_KEYS, dark = m->hle && !(lights & LIGHT_LCD);
    static int shake;
    int dx = lights & VIBRATING ? (++shake & 2 ? 2 : -2) : 0;
    HDC b = CreateCompatibleDC(dc);
    HBITMAP bm = CreateCompatibleBitmap(dc, PHONE_W, H);
    HGDIOBJ o = SelectObject(b, bm);
    RECT r = {0, 0, PHONE_W, H};
    HBRUSH bg = CreateSolidBrush(RGB(38, 42, 50));
    FillRect(b, &r, bg);
    DeleteObject(bg);
    for (int i = 0; i < 128 * 128; i++) {
        u16 v = (running && !off) ? m->lcd.fb[(i >> 7) * 132 + (i & 127)] : 0;
        u32 c = ((v >> 11) * 255u / 31) << 16 | (((v >> 5) & 63) * 255u / 63) << 8 | ((v & 31) * 255u / 31);
        px[i] = dark ? (c >> 2 & 0x3f3f3f) + (c >> 4 & 0x0f0f0f) : c;
    }
    BITMAPINFO bi = {{sizeof(BITMAPINFOHEADER), 128, -128, 1, 32, BI_RGB, 0, 0, 0, 0, 0}, {{0, 0, 0, 0}}};
    StretchDIBits(b, LX + dx, LY, LW, LW, 0, 0, 128, 128, px, &bi, DIB_RGB_COLORS, SRCCOPY);
    SetBkMode(b, TRANSPARENT);
    SelectObject(b, font_keys);
    SetTextColor(b, RGB(235, 238, 242));
    if (off) {
        RECT q = {LX, LY, LX + LW, LY + LW};
        DrawTextW(b, L"Powered off. Click End to turn on", -1, &q, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    for (int i = 0; i < NB; i++) {
        RECT q = {B[i].x + dx, B[i].y, B[i].x + B[i].w + dx, B[i].y + B[i].h};
        int code = B[i].code;
        COLORREF c = i == held      ? RGB(52, 120, 200)
                     : code == 0x50 ? lit ? RGB(64, 200, 110) : RGB(38, 110, 66)
                     : code == 0x51 ? lit ? RGB(235, 84, 84) : RGB(140, 46, 46)
                     : lit          ? RGB(120, 205, 250)
                                    : RGB(66, 72, 84);
        SetTextColor(b, lit && i != held ? RGB(10, 24, 40) : RGB(235, 238, 242));
        HBRUSH h = CreateSolidBrush(c);
        HGDIOBJ ob = SelectObject(b, h), op = SelectObject(b, GetStockObject(NULL_PEN));
        RoundRect(b, q.left, q.top, q.right, q.bottom, 10, 10);
        SelectObject(b, ob);
        SelectObject(b, op);
        DeleteObject(h);
        DrawTextW(b, B[i].t, -1, &q, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    BitBlt(dc, 0, 0, PHONE_W, H, b, 0, 0, SRCCOPY);
    SelectObject(b, o);
    DeleteObject(bm);
    DeleteDC(b);
}

/* ---- Emulation ---- */
static void log_message(void) {
    WCHAR t[400];
    wsprintfW(t, L"To %S: %S\r\n", m->hle->sms_to, m->hle->sms_text);
    int n = GetWindowTextLengthW(panel[ID_LOG]);
    SendMessageW(panel[ID_LOG], EM_SETSEL, (WPARAM)n, n);
    SendMessageW(panel[ID_LOG], EM_REPLACESEL, FALSE, (LPARAM)t);
}
static void step(void) {
    static LARGE_INTEGER f, last;
    static u64 last_save;
    static DWORD last_panel, last_clock;
    static double owed;
    LARGE_INTEGER t;
    if (!f.QuadPart) {
        QueryPerformanceFrequency(&f);
        QueryPerformanceCounter(&last);
    }
    QueryPerformanceCounter(&t);
    double elapsed = (double)(t.QuadPart - last.QuadPart) / (double)f.QuadPart;
    last = t;
    if (!off) {
        owed += elapsed * CPU_HZ;
        if (owed > CPU_HZ / 10.0) /* the computer fell behind: do not try to catch up */
            owed = CPU_HZ / 30.0;
        while (owed > 0 && !off) {
            u64 c = m->cpu.cycles;
            msm_run(m, 2000);
            owed -= (double)(m->cpu.cycles - c);
            if (bootkey && m->cpu.cycles > (u64)CPU_HZ * 3) {
                msm_power_key(m, false);
                bootkey = false;
            }
            if (!msm_powered(m)) {
                off = true;
                audio_silence();
                if (m->hle)
                    hle_reset(m);
                save();
            }
        }
        sim_event e;
        while (hle_poll(m, &e)) {
            audio_event(&e, m->cpu.cycles);
            if (e.type == SIM_SMS_SENT)
                log_message();
        }
        if (m->cpu.cycles < last_save)
            last_save = 0;
        if (m->flash_writes && m->cpu.cycles - last_save > (u64)CPU_HZ * 30) {
            last_save = m->cpu.cycles;
            save();
        }
    }
    DWORD now = GetTickCount();
    if (now - last_panel > 150) {
        last_panel = now;
        refresh_panel();
    }
    if (now - last_clock > 60000) {
        last_clock = now;
        sync_clock();
    }
    RECT r = {0, 0, PHONE_W, H};
    InvalidateRect(hw, &r, FALSE);
}

static LRESULT CALLBACK wp(HWND h, UINT u, WPARAM w, LPARAM l) {
    switch (u) {
    case WM_PAINT: {
        PAINTSTRUCT p;
        HDC d = BeginPaint(h, &p);
        paint(d);
        EndPaint(h, &p);
        return 0;
    }
    case WM_ERASEBKGND: {
        RECT r = {PHONE_W, 0, W, H};
        HDC d = (HDC)w;
        FillRect(d, &r, GetSysColorBrush(COLOR_BTNFACE));
        HGDIOBJ old = SelectObject(d, font_panel);
        SetBkColor(d, GetSysColor(COLOR_BTNFACE));
        SetTextColor(d, GetSysColor(COLOR_BTNTEXT));
        for (int i = 0; i < 4; i++) {
            RECT q = {PHONE_W + 8, GROUP[i].y + 8, PHONE_W + 302, GROUP[i].y + GROUP[i].h};
            DrawEdge(d, &q, EDGE_ETCHED, BF_RECT);
            TextOutW(d, PHONE_W + 18, GROUP[i].y, GROUP[i].t, lstrlenW(GROUP[i].t));
        }
        SelectObject(d, old);
        return 1;
    }
    case WM_COMMAND: panel_command(LOWORD(w), HIWORD(w)); return 0;
    case WM_HSCROLL: panel_slider((HWND)l, LOWORD(w)); return 0;
    case WM_ENTERSIZEMOVE: /* Windows runs its own message loop while the window is dragged */
        sizing = true;
        SetTimer(h, 1, 10, 0);
        return 0;
    case WM_EXITSIZEMOVE:
        sizing = false;
        KillTimer(h, 1);
        return 0;
    case WM_TIMER:
        if (sizing)
            step();
        return 0;
    case WM_LBUTTONDOWN: {
        SetFocus(h);
        int x = (short)LOWORD(l), y = (short)HIWORD(l);
        for (int i = 0; i < NB; i++)
            if (x >= B[i].x && x < B[i].x + B[i].w && y >= B[i].y && y < B[i].y + B[i].h) {
                held = i;
                SetCapture(h);
                press(B[i].code, true);
            }
        return 0;
    }
    case WM_LBUTTONUP: ReleaseCapture(); return 0;
    case WM_CAPTURECHANGED:
        if (held >= 0) {
            press(B[held].code, false);
            held = -1;
        }
        return 0;
    case WM_SYSKEYDOWN: /* F10 and Alt are left to Windows */ break;
    case WM_KEYDOWN: {
        int c = vk(w);
        if (c && !kd[w & 255]) {
            kd[w & 255] = 1;
            press(c, true);
        }
        return 0;
    }
    case WM_KEYUP: {
        int c = vk(w);
        if (c && kd[w & 255]) {
            kd[w & 255] = 0;
            press(c, false);
        }
        return 0;
    }
    case WM_KILLFOCUS:
        for (int i = 0; i < 256; i++)
            if (kd[i]) {
                kd[i] = 0;
                press(vk((WPARAM)i), false);
            }
        return 0;
    case WM_DESTROY:
        save();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, u, w, l);
}

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE hp, PWSTR cl, int sh) {
    (void)hp;
    (void)cl;
    int ac;
    WCHAR **av = CommandLineToArgvW(GetCommandLineW(), &ac);
    WCHAR dir[MAX_PATH], def[MAX_PATH + 32];
    INITCOMMONCONTROLSEX ic = {sizeof ic, ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&ic);
    m = msm_new();
    GetModuleFileNameW(0, dir, MAX_PATH);
    WCHAR *s = wcsrchr(dir, L'\\');
    if (s)
        *s = 0;
    _snwprintf(savep, MAX_PATH, L"%s\\rd5340_flash.bin", dir);
    _snwprintf(def, MAX_PATH + 31, L"%s\\RD534F11.bin", dir);
    bool ok = ac > 1 ? readf(av[1]) : (readf(savep) || readf(def));
    while (!ok) {
        WCHAR p[MAX_PATH] = L"";
        OPENFILENAMEW o = {0};
        o.lStructSize = sizeof o;
        o.lpstrFilter = L"RD5340 firmware (*.bin)\0*.bin\0All files\0*.*\0";
        o.lpstrFile = p;
        o.nMaxFile = MAX_PATH;
        o.lpstrTitle = L"Choose RD534F11.bin";
        o.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&o))
            return 0;
        ok = readf(p);
        if (!ok)
            MessageBoxW(0, L"This file does not look like an RD5340 firmware image.", L"RD5340",
                        MB_ICONERROR);
    }
    hle_attach(m);
    sound_found = audio_open();
    WNDCLASSW c = {0};
    c.lpfnWndProc = wp;
    c.hInstance = hi;
    c.lpszClassName = L"rd5340";
    c.hCursor = LoadCursorW(0, (LPCWSTR)IDC_ARROW);
    RegisterClassW(&c);
    RECT r = {0, 0, W, H};
    DWORD st = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&r, st, FALSE);
    font_keys = CreateFontW(-15, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                            L"Segoe UI");
    font_panel = CreateFontW(-13, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                             L"Segoe UI");
    hw = CreateWindowW(L"rd5340", L"RD5340 - MSM6025 emulator", st, CW_USEDEFAULT, CW_USEDEFAULT,
                       r.right - r.left, r.bottom - r.top, 0, 0, hi, 0);
    make_panel();
    ShowWindow(hw, sh);
    SetFocus(hw);
    power_on();
    MSG g;
    for (;;) {
        while (PeekMessageW(&g, 0, 0, 0, PM_REMOVE)) {
            if (g.message == WM_QUIT) {
                audio_close();
                return 0;
            }
            TranslateMessage(&g);
            DispatchMessageW(&g);
        }
        step();
        Sleep(8);
    }
}
