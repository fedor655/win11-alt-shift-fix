"""Shows the Alt+Shift bug of Windows 11 in a window of its own, or shows that it is gone.

    python repro.py              the window answers a released key 30 ms late, like a busy program
    python repro.py --lag 0      the window answers at once
    python repro.py --lag 0 --work 8          the window has 8 ms of real work to do for a released key
    python repro.py --lag 0 --work 8 --load 2     the same with two other busy programs per CPU core

Needs Windows, Python 3.8+ and two input languages. It opens a small window and presses ONLY Alt+Shift, only while
that window is in front. Any key press or click of yours stops it. Shift is released first and Alt 6 ms later,
which is how people press it when they type fast.
"""
import argparse, ctypes, ctypes.wintypes as w, hashlib, json, os, statistics, subprocess, sys, threading, time

ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
ap.add_argument('--lag', type=float, default=30, help='ms the window needs to handle a released key (default 30)')
ap.add_argument('--work', type=float, default=0, help='ms of processor work for a released key, measured on a free processor (default 0)')
ap.add_argument('--gap', type=float, default=6, help='ms between releasing Shift and releasing Alt (default 6)')
ap.add_argument('--count', type=int, default=20, help='how many presses (default 20)')
ap.add_argument('--load', type=int, nargs='?', const=1, default=0, help='run this many busy programs per CPU core during the test')
ap.add_argument('--json', help='also write the result to this file')
opt = ap.parse_args()

u, k, now, P = ctypes.WinDLL('user32'), ctypes.WinDLL('kernel32'), time.perf_counter, ctypes.c_void_p
LRESULT = ctypes.c_ssize_t
PROC = ctypes.WINFUNCTYPE(LRESULT, w.HWND, w.UINT, w.WPARAM, w.LPARAM)
u.DefWindowProcW.argtypes, u.DefWindowProcW.restype = [w.HWND, w.UINT, w.WPARAM, w.LPARAM], LRESULT
u.CreateWindowExW.argtypes, u.CreateWindowExW.restype = [w.DWORD, w.LPCWSTR, w.LPCWSTR, w.DWORD] + [ctypes.c_int] * 4 + [P] * 4, P
u.GetForegroundWindow.restype = P
u.GetKeyboardLayout.argtypes, u.GetKeyboardLayout.restype = [w.DWORD], P
u.SetForegroundWindow.argtypes = u.SetFocus.argtypes = u.DestroyWindow.argtypes = [P]
u.GetRawInputData.argtypes = [P, w.UINT, P, ctypes.POINTER(w.UINT), w.UINT]
u.MsgWaitForMultipleObjectsEx.argtypes = [w.DWORD, P, w.DWORD, w.DWORD, w.DWORD]


class WNDCLASS(ctypes.Structure):
    _fields_ = [('style', w.UINT), ('proc', PROC), ('a', ctypes.c_int), ('b', ctypes.c_int), ('inst', w.HANDLE), ('icon', w.HANDLE),
                ('cursor', w.HANDLE), ('brush', w.HANDLE), ('menu', w.LPCWSTR), ('name', w.LPCWSTR)]


class INPUT(ctypes.Structure):
    _fields_ = [('type', w.DWORD), ('pad', w.DWORD), ('vk', w.WORD), ('scan', w.WORD), ('flags', w.DWORD), ('time', w.DWORD),
                ('extra', ctypes.c_size_t), ('rest', ctypes.c_byte * 8)]


class LASTINPUT(ctypes.Structure):
    _fields_ = [('size', w.UINT), ('time', w.DWORD)]


class RAWDEVICE(ctypes.Structure):
    _fields_ = [('page', w.USHORT), ('usage', w.USHORT), ('flags', w.DWORD), ('hwnd', P)]


class RAWINPUT(ctypes.Structure):
    _fields_ = [('type', w.DWORD), ('size', w.DWORD), ('device', P), ('wparam', w.WPARAM), ('data', ctypes.c_ubyte * 64)]


ALT, SHIFT, NOTHING = (0xA4, 0x38), (0xA0, 0x2A), (0xE8, 0)
held, stop, first_up, changes = set(), None, 0.0, []


def send(key, up):
    i = INPUT(1, 0, key[0], key[1], 2 if up else 0, 0, 0)
    u.SendInput(1, ctypes.byref(i), ctypes.sizeof(i))
    (held.discard if up else held.add)(key)


def work(rounds):
    hashlib.pbkdf2_hmac('sha256', b'x', b'y', rounds)               # plain computation that lets other threads of this script run


def rounds_per_ms():
    best = 1e9
    for _ in range(12):
        t = now()
        work(10000)
        best = min(best, now() - t)
    return 10000 / (best * 1000)


def idle():
    last = LASTINPUT(8, 0)
    u.GetLastInputInfo(ctypes.byref(last))
    return ((k.GetTickCount() - last.time) & 0xFFFFFFFF) / 1000


@PROC
def window(h, m, wp, lp):
    global stop
    if m == 0xFF:                                                   # a real keyboard or mouse button, not our own presses
        r, size = RAWINPUT(), w.UINT(ctypes.sizeof(RAWINPUT))
        if u.GetRawInputData(lp, 0x10000003, ctypes.byref(r), ctypes.byref(size), 24) not in (0, 0xFFFFFFFF) and r.device:
            if r.type == 1 or r.type == 0 and (r.data[4] | r.data[5]):
                stop = 'stopped by your key or click'
    elif m in (0x101, 0x105) and wp in (0x10, 0x12):                # Alt or Shift released: be as slow as asked
        if opt.lag:
            time.sleep(opt.lag / 1000)
        if opt.work:
            work(work_rounds)
    elif m == 0x112 and wp & 0xFFF0 == 0xF100:                      # Alt must not open the window menu
        return 0
    elif m == 0x10:
        stop = 'window closed'
        return 0
    return u.DefWindowProcW(h, m, wp, lp)


def pump(until):
    msg, layout = w.MSG(), u.GetKeyboardLayout(0)
    while now() < until and not stop:
        u.MsgWaitForMultipleObjectsEx(0, None, 1, 0x04FF, 4)
        while u.PeekMessageW(ctypes.byref(msg), None, 0, 0, 1):
            u.TranslateMessage(ctypes.byref(msg))
            u.DispatchMessageW(ctypes.byref(msg))
            x = u.GetKeyboardLayout(0)
            if x != layout:
                layout = x
                changes.append(now())


def press(hwnd):
    """Runs in its own thread, so that a slow window does not slow the fingers down."""
    global first_up
    start = now()
    for ms, key, up in ((0, SHIFT, 0), (15, ALT, 0), (105, SHIFT, 1), (105 + opt.gap, ALT, 1)):
        while now() - start < ms / 1000:
            time.sleep(0.0005)
        if not up and u.GetForegroundWindow() != hwnd:
            return
        if up and key is SHIFT:
            first_up = now()
        send(key, up)


if u.GetKeyboardLayoutList(0, None) < 2:
    sys.exit('Two input languages are needed.')
work_rounds = max(1, int(opt.work * rounds_per_ms()))
print('waiting until you leave the keyboard and mouse alone for 3 seconds...', flush=True)
deadline = now() + 300
while idle() < 3:
    if now() > deadline:
        sys.exit('No pause, not started.')
    time.sleep(0.2)

ctypes.WinDLL('winmm').timeBeginPeriod(1)
before_window = u.GetForegroundWindow()
c = WNDCLASS(proc=window, brush=6, name='AltShiftRepro')
u.RegisterClassW(ctypes.byref(c))
x, y = (u.GetSystemMetrics(0) - 560) // 2, (u.GetSystemMetrics(1) - 150) // 2
hwnd = u.CreateWindowExW(8, 'AltShiftRepro', 'Alt+Shift test', 0x10C80000, x, y, 560, 150, None, None, None, None)
u.CreateWindowExW(0, 'STATIC', 'Pressing Alt+Shift by itself. Any key or click of yours stops it.', 0x50000001, 20, 40, 500, 40, hwnd, None, None, None)
devices = (RAWDEVICE * 2)(RAWDEVICE(1, 6, 0x100, hwnd), RAWDEVICE(1, 2, 0x100, hwnd))
u.RegisterRawInputDevices(devices, 2, ctypes.sizeof(RAWDEVICE))
send(NOTHING, 0)
send(NOTHING, 1)
u.SetForegroundWindow(hwnd)
u.SetFocus(hwnd)
pump(now() + 0.4)
if u.GetForegroundWindow() != hwnd:
    sys.exit('The test window could not come to the front.')

busy = [subprocess.Popen([sys.executable, '-c', 'while True: pass'], creationflags=0x08000000) for _ in range(os.cpu_count() * opt.load)]
switched, rolled_back, nothing, took = 0, 0, 0, []
try:
    if busy:
        pump(now() + 2.5)
    for _ in range(opt.count):
        if stop or u.GetForegroundWindow() != hwnd:
            stop = stop or 'another window came to the front'
            break
        before, changes[:] = u.GetKeyboardLayout(0), []
        t = threading.Thread(target=press, args=(hwnd,))
        t.start()
        while t.is_alive() and not stop:
            pump(now() + 0.005)
        t.join()
        pump(now() + 0.4)
        if stop:
            break
        if changes:
            took.append((changes[0] - first_up) * 1000)
        if u.GetKeyboardLayout(0) != before:
            switched += 1
        elif changes:
            rolled_back += 1
        else:
            nothing += 1
finally:
    for p in busy:
        p.kill()
    for key in list(held):
        send(key, 1)
    u.DestroyWindow(hwnd)
    if before_window:
        u.SetForegroundWindow(P(before_window))

total = switched + rolled_back + nothing
result = {'lag_ms': opt.lag, 'work_ms': opt.work, 'busy_programs_per_core': opt.load, 'presses': total, 'switched': switched, 'changed_and_rolled_back': rolled_back, 'no_change': nothing,
          'ms_to_switch_median': round(statistics.median(took), 1) if took else None, 'ms_to_switch_max': round(max(took), 1) if took else None}
print(f"presses {total}: language switched {switched}, changed and rolled back {rolled_back}, no change {nothing}"
      + (f" | the program switched after {result['ms_to_switch_median']} ms (median), {result['ms_to_switch_max']} ms (longest)" if took else ''))
if stop:
    print('ended early:', stop)
if opt.json:
    with open(opt.json, 'w', encoding='utf8') as f:
        json.dump(result, f)
