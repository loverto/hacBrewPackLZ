"""
Opens the GUI and walks through its windows and states, saving a screenshot of each and checking that it behaves.
Clicks are sent to the windows themselves, so the mouse stays where it is. Windows open for a short while as it runs.
It uses its own settings file, and the file it compresses is a temporary copy, so nothing is written beside the original.

    python tests\\gui_shots.py <hacbrewpacklz-gui.exe> <keys folder> <small.nsp> <large.nsp> <work folder> <folder for screenshots> [more paths to list]...

The large NSP should take at least half a minute to compress. It's compressed only until the Stop button is tested,
into the work folder, which should have a few GB free.
"""
import ctypes
import ctypes.wintypes as wt
import os
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import winshot

user32 = ctypes.WinDLL('user32', use_last_error=True)
user32.FindWindowW.argtypes = [wt.LPCWSTR, wt.LPCWSTR]
user32.FindWindowW.restype = wt.HWND
user32.FindWindowExW.argtypes = [wt.HWND, wt.HWND, wt.LPCWSTR, wt.LPCWSTR]
user32.FindWindowExW.restype = wt.HWND
user32.ChildWindowFromPointEx.argtypes = [wt.HWND, wt.POINT, wt.UINT]
user32.ChildWindowFromPointEx.restype = wt.HWND
user32.PostMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.SendMessageW.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPARAM]
user32.SendMessageW.restype = ctypes.c_ssize_t
user32.SetWindowPos.argtypes = [wt.HWND, wt.HWND, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_int, wt.UINT]
user32.GetClientRect.argtypes = [wt.HWND, ctypes.POINTER(wt.RECT)]
user32.IsWindow.argtypes = [wt.HWND]
user32.IsWindowVisible.argtypes = [wt.HWND]
user32.GetWindowTextW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]
SendText = ctypes.WinDLL('user32').SendMessageW
SendText.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPCWSTR]
SendText.restype = ctypes.c_ssize_t
GetText = ctypes.WinDLL('user32').SendMessageW
GetText.argtypes = [wt.HWND, wt.UINT, wt.WPARAM, wt.LPWSTR]
GetText.restype = ctypes.c_ssize_t

WM_SETTEXT = 0x000C
WM_GETTEXT = 0x000D
WM_CLOSE = 0x0010
WM_KEYDOWN = 0x0100
WM_COMMAND = 0x0111
WM_MOUSEMOVE = 0x0200
WM_LBUTTONDOWN = 0x0201
WM_LBUTTONUP = 0x0202
SWP_NOMOVE = 2
SWP_NOZORDER = 4
VK_ESCAPE = 0x1B
IDOK = 1
IDCANCEL = 2
IDYES = 6

WINDOW_CLASS = 'hacBrewPackLZ.Window'
POPUP_CLASS = 'hacBrewPackLZ.Popup'

failures = 0
shots = ''
settings = ''
layout_file = ''


def report(name, ok, extra=''):
    global failures
    failures += 0 if ok else 1
    print(f"{'PASS' if ok else 'FAIL'}: {name}{' - ' + extra if extra and not ok else ''}", flush=True)


def lparam(x, y):
    return (y << 16) | (x & 0xFFFF)


def click(hwnd, x, y, settle=0.25):
    user32.SendMessageW(hwnd, WM_MOUSEMOVE, 0, lparam(x, y))
    user32.PostMessageW(hwnd, WM_LBUTTONDOWN, 1, lparam(x, y))
    user32.PostMessageW(hwnd, WM_LBUTTONUP, 0, lparam(x, y))
    time.sleep(settle)


def hover(hwnd, x, y):
    user32.SendMessageW(hwnd, WM_MOUSEMOVE, 0, lparam(x, y))
    time.sleep(0.15)


def wait_for_name(layout, name, seconds=5):
    """Whether the main window shows the button or box of that name, in time."""
    deadline = time.time() + seconds
    while layout.text(name) is None and time.time() < deadline:
        time.sleep(0.1)
    return layout.text(name) is not None


def sections(layout):
    """The options' sections down the side, by their names in the layout, in order."""
    names = []
    while layout.text(f'section_{len(names)}') is not None:
        names.append(f'section_{len(names)}')
    return names


def section_titled(layout, title):
    return next((name for name in sections(layout) if layout.text(name) == title), None)


def edit_at(window, x, y):
    """The text box of the main window at that point, which is a window of its own."""
    point = wt.POINT(x, y)
    return user32.ChildWindowFromPointEx(window, point, 1)


def client_size(hwnd):
    rect = wt.RECT()
    user32.GetClientRect(hwnd, ctypes.byref(rect))
    return rect.right, rect.bottom


# The program the test started. Only its windows are looked for, so a copy someone has open is never touched.
own_pid = None

EnumWindowsProc = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
user32.EnumWindows.argtypes = [EnumWindowsProc, wt.LPARAM]
user32.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
user32.GetClassNameW.argtypes = [wt.HWND, wt.LPWSTR, ctypes.c_int]


def find(cls, title, seconds=10):
    """A window of the program the test started with this class and title, or of any program for Windows' own dialogs."""
    deadline = time.time() + seconds
    while time.time() < deadline:
        found = []

        def each(hwnd, _):
            pid = wt.DWORD()
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
            if own_pid is not None and pid.value != own_pid:
                return True
            name = ctypes.create_unicode_buffer(256)
            user32.GetClassNameW(hwnd, name, 256)
            text = ctypes.create_unicode_buffer(256)
            user32.GetWindowTextW(hwnd, text, 256)
            if name.value == cls and text.value == title:
                found.append(hwnd)
                return False
            return True

        user32.EnumWindows(EnumWindowsProc(each), 0)
        if found:
            return found[0]
        time.sleep(0.05)
    return None


def shot(hwnd, name):
    time.sleep(0.15)
    winshot.capture(hwnd, os.path.join(shots, name + '.png'))


def close(hwnd):
    user32.PostMessageW(hwnd, WM_CLOSE, 0, 0)
    deadline = time.time() + 5
    while user32.IsWindow(hwnd) and time.time() < deadline:
        time.sleep(0.05)
    return not user32.IsWindow(hwnd)


class Layout:
    """Where the main window's buttons are, from what it writes each time it lays itself out (HACBREWPACKLZ_GUI_LAYOUT)."""

    def __init__(self, hwnd, scale=1.0):
        self.hwnd = hwnd
        self.scale = scale

    def s(self, value):
        return int(value * self.scale)

    @property
    def size(self):
        return client_size(self.hwnd)

    def where(self, name):
        """The middle of a button, waiting a moment for it to be laid out where it's expected to be shown."""
        deadline = time.time() + 3
        while True:
            try:
                with open(layout_file, encoding='utf-8') as f:
                    for line in f:
                        parts = line.split()
                        if parts and parts[0] == name:
                            x, y, w, h = map(int, parts[1:5])
                            return x, y, w, h
            except OSError:
                pass
            if time.time() > deadline:
                raise AssertionError(f'{name} is not on the window')
            time.sleep(0.1)

    def text(self, name):
        """What a button says, as the window last laid it out, or None while it isn't shown."""
        try:
            with open(layout_file, encoding='utf-8') as f:
                for line in f:
                    parts = line.rstrip('\n').split(' ', 5)
                    if parts and parts[0] == name:
                        return parts[5] if len(parts) > 5 else ''
        except OSError:
            pass
        return None

    def middle(self, name):
        x, y, w, h = self.where(name)
        return x + w // 2, y + h // 2

    def options(self):
        return self.middle('options')

    def more(self):
        return self.middle('more')

    def add(self):
        return self.middle('add')

    def compress(self):
        return self.middle('compress')

    def analyze(self):
        return self.middle('analyze')

    def details(self):
        return self.middle('details')

    def stop(self):
        return self.middle('stop')

    def add_files(self):
        return self.middle('add_files')

    def search(self):
        return self.middle('search')


def write_settings(*lines, welcomed=True):
    """Every run but the welcome's own is one where the welcome has been and gone."""
    with open(settings, 'w', encoding='utf-8') as f:
        f.write('\n'.join([*lines, *(['welcomed=1'] if welcomed else [])]) + '\n')


def open_gui(tool, cwd, inputs, **env):
    environment = dict(os.environ)
    environment['HACBREWPACKLZ_SETTINGS'] = settings
    environment['HACBREWPACKLZ_GUI_LAYOUT'] = layout_file
    if os.path.exists(layout_file):
        os.remove(layout_file)
    environment.update(env)
    global own_pid
    process = subprocess.Popen([tool, *inputs], cwd=cwd, env=environment)
    own_pid = process.pid
    window = find(WINDOW_CLASS, 'hacBrewPackLZ')
    return process, window


def stop_process(process):
    # Along with the crash handler, if that's what is holding it open, so no dialog stays behind on the desktop.
    subprocess.run(['taskkill', '/PID', str(process.pid), '/T', '/F'], capture_output=True, stdin=subprocess.DEVNULL)
    process.wait(8)


def finish(process, window):
    if window and user32.IsWindow(window):
        close(window)
    try:
        code = process.wait(15)
    except subprocess.TimeoutExpired:
        stop_process(process)
        report('the program ends when closed', False)
        return False
    if code != 0:
        report('the program ends cleanly', False, f'exit code {code & 0xFFFFFFFF:#x}')
    return code == 0


def walk_welcome(tool, keys):
    """The first run opens on the welcome, in the main window where the list goes, until Start. It only comes the once."""
    write_settings('--noautoupdate=1', welcomed=False)
    process, window = open_gui(tool, keys, [])
    if not window:
        return
    layout = Layout(window)
    deadline = time.time() + 5
    while layout.text('start') is None and time.time() < deadline:
        time.sleep(0.1)
    report('the first run opens on the welcome', layout.text('start') == 'Start', str(layout.text('start')))
    report('with nothing of the list showing yet', layout.text('add_files') is None and layout.text('options') is None)
    shot(window, 'welcome')
    with open(settings, encoding='utf-8') as f:
        report('it waits for Start before counting as seen', 'welcomed' not in f.read())
    if layout.text('start') is not None:
        click(window, *layout.middle('start'))
        deadline = time.time() + 5
        while layout.text('add_files') is None and time.time() < deadline:
            time.sleep(0.1)
        report('start goes on to the list', layout.text('add_files') is not None and layout.text('start') is None)
        shot(window, 'welcome_started')
    with open(settings, encoding='utf-8') as f:
        report('having been welcomed is kept', 'welcomed=1' in f.read())
    finish(process, window)

    process, window = open_gui(tool, keys, [])
    layout = Layout(window)
    deadline = time.time() + 5
    while layout.text('add_files') is None and time.time() < deadline:
        time.sleep(0.1)
    report('the welcome only comes the once', layout.text('start') is None and layout.text('add_files') is not None)

    # It can be had again, from the end of the options.
    click(window, *layout.options())
    if wait_for_name(layout, 'section_0') and section_titled(layout, 'This app'):
        click(window, *layout.middle(section_titled(layout, 'This app')))
        click(window, *layout.middle('show-welcome'))
        report('the options show the welcome again', wait_for_name(layout, 'start'))
        click(window, *layout.middle('start'))
        report('and start goes back to the list', wait_for_name(layout, 'add_files'))
    finish(process, window)
    write_settings()


def walk_empty(tool, keys):
    # A report goes in a folder of the test's own, rather than on the desktop of whoever runs this.
    reports = tempfile.mkdtemp(prefix='hbplz_reports_')
    process, window = open_gui(tool, keys, [], HACBREWPACKLZ_REPORT_FOLDER=reports)
    report('the main window opens', bool(window))
    if not window:
        return
    time.sleep(0.8)
    shot(window, 'empty')
    layout = Layout(window)

    click(window, *layout.more())
    popup = find(POPUP_CLASS, '', 3)
    report('the more menu opens', bool(popup))
    if popup:
        hover(popup, 40, 20)
        shot(popup, 'menu')
        user32.PostMessageW(popup, WM_KEYDOWN, VK_ESCAPE, 0)
        time.sleep(0.2)

    click(window, *layout.options())
    report('options open, in the main window', wait_for_name(layout, 'done') and wait_for_name(layout, 'back'))
    if layout.text('done') is not None:
        # What's only for building NSPs by hand stays on the command line.
        report('the options are only what the GUI goes by', [layout.text(n) for n in sections(layout)] == ['Compression', 'Which titles are worth it', 'Output', 'Keys', 'This app'],
               str([layout.text(n) for n in sections(layout)]))
        for page, name in enumerate(sections(layout)):
            click(window, *layout.middle(name))
            shot(window, f'options_{page}')
            for flag in ('keepncadir', 'ncadir', 'keygeneration', 'keyareakey', 'sdkversion', 'plaintext', 'nosignncasig2', 'titleversion', 'requiredsystemversion',
                         'blocksize', 'tempdir'):
                if layout.text(flag) is not None:
                    report(f'--{flag} is only on the command line', False)
        click(window, *layout.middle(section_titled(layout, 'Which titles are worth it')))
        click(window, *layout.middle('minsaving'))
        popup = find(POPUP_CLASS, '', 2)
        report('a choice opens its list', bool(popup))
        if popup:
            shot(popup, 'dropdown')
            user32.PostMessageW(popup, WM_KEYDOWN, VK_ESCAPE, 0)
            time.sleep(0.2)
        click(window, *layout.middle('done'))
        report('options close', wait_for_name(layout, 'add_files') and layout.text('done') is None)

    click(window, *layout.more())
    popup = find(POPUP_CLASS, '', 3)
    if popup:
        click(popup, 60, 20)
    # All there is to ask is which NSP, so it goes straight to the picker.
    dialog = find('#32770', 'Choose an NSP to check', 5)
    report('check an NSP opens a picker', bool(dialog))
    if dialog:
        shot(dialog, 'verify')
        time.sleep(1)
        user32.PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0)
        deadline = time.time() + 10
        while user32.IsWindow(dialog) and time.time() < deadline:
            time.sleep(0.05)
        report('cancelling it goes back to the list', not user32.IsWindow(dialog) and wait_for_name(layout, 'add_files'))

    # Help is second on the menu of an empty list, after checking an NSP.
    click(window, *layout.more())
    popup = find(POPUP_CLASS, '', 3)
    if popup:
        click(popup, 60, 4 + 32 + 16)
    report('help opens', wait_for_name(layout, 'report'))
    if layout.text('report') is not None:
        shot(window, 'help')
        click(window, *layout.middle('topic_1'))
        time.sleep(0.3)
        shot(window, 'help_topic')
        click(window, *layout.middle('report'))
        saved = os.path.join(reports, 'hacBrewPackLZ report.txt')
        deadline = time.time() + 5
        while not os.path.exists(saved) and time.time() < deadline:
            time.sleep(0.1)
        report('report a problem saves a report', os.path.exists(saved), str(os.listdir(reports)))
        deadline = time.time() + 3
        while layout.text('report') != 'Open GitLab' and time.time() < deadline:
            time.sleep(0.1)
        report('and then offers where to post it', layout.text('report') == 'Open GitLab', str(layout.text('report')))
        shot(window, 'help_reported')
        click(window, *layout.middle('back'))
        report('back goes back to the list from help', wait_for_name(layout, 'add_files'))
    shutil.rmtree(reports, ignore_errors=True)

    click(window, *layout.more())
    popup = find(POPUP_CLASS, '', 3)
    if popup:
        click(popup, 60, 4 + 64 + 16)
    report('about opens', wait_for_name(layout, 'done'))
    if layout.text('done') is not None:
        shot(window, 'about')
        click(window, *layout.middle('back'))
        report('back goes back to the list', wait_for_name(layout, 'add_files'))

    report('closes when asked', finish(process, window))


def walk_search(tool, keys, location):
    process, window = open_gui(tool, keys, [])
    if not window:
        return
    time.sleep(0.8)
    layout = Layout(window)
    click(window, *layout.search())
    report('search opens, in the main window', wait_for_name(layout, 'add_chosen'))
    if layout.text('add_chosen') is None:
        finish(process, window)
        return
    # It starts on the Downloads folder by itself, so whatever that's still doing is stopped first, or the click below would only stop it.
    if layout.text('search_go') == 'Stop':
        click(window, *layout.middle('search_go'))
        time.sleep(0.5)
    SendText(edit_at(window, *layout.middle('location')), WM_SETTEXT, 0, location)
    click(window, *layout.middle('search_go'))
    time.sleep(2)
    shot(window, 'search_results')

    SendText(edit_at(window, *layout.middle('filter')), WM_SETTEXT, 0, 'knight')
    time.sleep(0.5)
    shot(window, 'search_filtered')

    # Add what's chosen, which goes back to the list with it.
    click(window, *layout.middle('add_chosen'))
    time.sleep(4)
    report('search adds what was chosen', layout.text('add_chosen') is None and layout.text('add') is not None)
    shot(window, 'after_search')
    finish(process, window)


def walk_titles(tool, keys, nsp, extra):
    process, window = open_gui(tool, keys, [nsp, *extra])
    if not window:
        report('the main window opens with files', False)
        return
    time.sleep(5)
    shot(window, 'titles')
    layout = Layout(window)
    width, height = layout.size

    hover(window, width // 2, 62 + 34 + 28)
    shot(window, 'titles_hover')

    click(window, *layout.analyze())
    time.sleep(2.5)
    shot(window, 'analyzing')
    time.sleep(60)
    shot(window, 'analyzed')

    click(window, *layout.more())
    popup = find(POPUP_CLASS, '', 3)
    report('More opens with extracting first', bool(popup))
    if popup:
        shot(popup, 'more_with_games')
        user32.PostMessageW(popup, WM_KEYDOWN, VK_ESCAPE, 0)
        time.sleep(0.2)

    user32.SetWindowPos(window, None, 0, 0, 676, 499, SWP_NOMOVE | SWP_NOZORDER)
    time.sleep(0.3)
    shot(window, 'small')
    user32.SetWindowPos(window, None, 0, 0, 1200, 760, SWP_NOMOVE | SWP_NOZORDER)
    time.sleep(0.3)
    shot(window, 'large')
    report('closes with a list', finish(process, window))


def walk_compress(tool, keys, nsp):
    process, window = open_gui(tool, keys, [nsp])
    if not window:
        report('the main window opens for compressing', False)
        return
    time.sleep(3)
    layout = Layout(window)
    click(window, *layout.compress())

    folder = os.path.dirname(nsp)
    deadline = time.time() + 120
    made = []
    while time.time() < deadline:
        made = [f for f in os.listdir(folder) if '[LZ4]' in f and f.endswith('.nsp')]
        if made:
            break
        time.sleep(0.3)
    time.sleep(1)
    report('compressing makes an NSP beside the input', len(made) == 1, str(os.listdir(folder)))
    shot(window, 'compressed')

    # The log is a text box of its own lying over the list, so it has to really go when Details is clicked again.
    log = user32.FindWindowExW(window, None, 'EDIT', None)
    click(window, *layout.details())
    time.sleep(0.3)
    shot(window, 'details')
    report('Details opens the log', bool(log) and bool(user32.IsWindowVisible(log)))
    click(window, *layout.details())
    time.sleep(0.3)
    shot(window, 'details_closed')
    report('clicking Details again closes it', bool(log) and not user32.IsWindowVisible(log))
    click(window, *layout.details())
    time.sleep(0.3)
    report('and clicking again opens it', bool(log) and bool(user32.IsWindowVisible(log)))

    # With everything compressed, the big button sends it to the Switch instead, and Stop in its place ends that.
    shot(window, 'send_next')
    click(window, *layout.compress())
    time.sleep(1.5)
    shot(window, 'sending')
    click(window, *layout.stop())
    time.sleep(1.5)
    shot(window, 'sending_stopped')
    report('closes after a job', finish(process, window))


# Where the first row's tick box is, from the top left as the window's layout has it.
FIRST_TICK = (46, 62 + 34 + 28)


def walk_minimum(tool, keys, nsp):
    """Unticking a title, and the minimum saving leaving one out until it's ticked by hand."""
    folder = os.path.dirname(nsp)

    def made():
        return [f for f in os.listdir(folder) if '[LZ4]' in f and f.endswith('.nsp')]

    for old in made():
        os.remove(os.path.join(folder, old))

    process, window = open_gui(tool, keys, [nsp])
    if not window:
        report('the main window opens for ticking', False)
        return
    time.sleep(3)
    layout = Layout(window)
    click(window, *FIRST_TICK)
    time.sleep(0.3)
    shot(window, 'unticked')
    click(window, *layout.compress())
    time.sleep(3)
    report('an unticked title is not compressed', not made(), str(made()))
    finish(process, window)

    # It should save far less than this, so the minimum leaves it out.
    write_settings('--minsaving=50%')
    process, window = open_gui(tool, keys, [nsp])
    if not window:
        report('the main window opens with a minimum', False)
        return
    time.sleep(3)
    layout = Layout(window)
    click(window, *layout.analyze())
    time.sleep(12)
    shot(window, 'below_minimum')
    click(window, *layout.compress())
    time.sleep(3)
    report('a title below the minimum is left out', not made(), str(made()))

    click(window, *FIRST_TICK)
    time.sleep(0.3)
    click(window, *layout.compress())
    deadline = time.time() + 120
    while not made() and time.time() < deadline:
        time.sleep(0.3)
    time.sleep(1)
    report('ticking it by hand compresses it anyway', len(made()) == 1, str(os.listdir(folder)))
    shot(window, 'ticked_by_hand')
    report('closes after ticking', finish(process, window))
    write_settings()
    for old in made():
        os.remove(os.path.join(folder, old))


def walk_stop(tool, keys, large, work):
    """A real job on a big file: its progress, Stop, and closing the window part way through."""
    folder = os.path.join(work, 'stop')
    os.makedirs(folder, exist_ok=True)
    write_settings(f'--nspdir={folder}')
    process, window = open_gui(tool, keys, [large])
    if not window:
        report('the main window opens for stopping', False)
        return
    time.sleep(5)
    layout = Layout(window)
    click(window, *layout.compress())
    time.sleep(15)
    shot(window, 'progress')
    left = os.listdir(folder)
    report('a job in progress is writing', any(f.endswith('.part') for f in left), str(left))

    click(window, *layout.stop())
    time.sleep(4)
    shot(window, 'stopped')
    left = os.listdir(folder)
    report('Stop leaves nothing behind', not left, str(left))

    # Now the same again, by closing the window and answering yes.
    click(window, *layout.compress())
    time.sleep(8)
    user32.PostMessageW(window, WM_CLOSE, 0, 0)
    question = find('#32770', 'hacBrewPackLZ', 5)
    report('closing during a job asks first', bool(question))
    if question:
        shot(question, 'close_question')
        user32.PostMessageW(question, WM_COMMAND, IDYES, 0)
    deadline = time.time() + 20
    while process.poll() is None and time.time() < deadline:
        time.sleep(0.2)
    report('then it stops and closes', process.poll() == 0, str(process.poll()))
    left = os.listdir(folder)
    report('and leaves nothing behind', not left, str(left))
    if process.poll() is None:
        stop_process(process)
    write_settings()


def type_name(edit, name):
    """
    The picker empties its name box once it has loaded, which can take a while on a busy PC, so this checks it stays.
    OK must wait for that too: pressed any earlier, Windows' picker hangs and even Cancel won't close it, in any program.
    """
    buffer = ctypes.create_unicode_buffer(1024)
    deadline = time.time() + 20
    while time.time() < deadline:
        SendText(edit, WM_SETTEXT, 0, name)
        time.sleep(1)
        GetText(edit, WM_GETTEXT, 1024, buffer)
        if buffer.value == name:
            return True
    return False


def walk_dialog(tool, keys, nsp):
    process, window = open_gui(tool, keys, [])
    if not window:
        return
    time.sleep(0.8)
    click(window, *Layout(window).add_files())
    dialog = find('#32770', 'Add game files', 5)
    report('the add files picker opens', bool(dialog))
    if dialog:
        shot(dialog, 'picker')
        edit = dialog
        for cls in ('ComboBoxEx32', 'ComboBox', 'Edit'):
            edit = user32.FindWindowExW(edit, None, cls, None) if edit else None
        typed = bool(edit) and type_name(edit, nsp)
        report('its name box takes a path', typed)

        user32.PostMessageW(window, WM_CLOSE, 0, 0)
        time.sleep(0.5)
        report('the main window stays open while the picker is', bool(user32.IsWindow(window)))

        if typed:
            user32.PostMessageW(dialog, WM_COMMAND, IDOK, 0)
        deadline = time.time() + 15
        while typed and user32.IsWindow(dialog) and time.time() < deadline:
            time.sleep(0.05)
        report('the picker takes the file', typed and not user32.IsWindow(dialog))
        if user32.IsWindow(dialog):
            user32.PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0)
        time.sleep(3)
        shot(window, 'picked')
    report('closes after the picker', finish(process, window))


def walk_pick_compressed(tool, keys, work):
    """
    Someone picks only a game that's already compressed with Add files. It has to show up, ticked, with Send to Switch
    to do next, rather than being hidden as a compressed copy beside its original would be, which looks like nothing
    was picked at all.
    """
    made = [f for f in os.listdir(work) if '[LZ4]' in f and f.endswith('.nsp')]
    if not made:
        report('a compressed game to pick', False, 'compressing made none')
        return
    alone = os.path.join(work, 'picked')
    os.makedirs(alone, exist_ok=True)
    compressed = os.path.join(alone, made[0])
    shutil.copyfile(os.path.join(work, made[0]), compressed)

    process, window = open_gui(tool, keys, [])
    if not window:
        return
    time.sleep(0.8)
    click(window, *Layout(window).add_files())
    dialog = find('#32770', 'Add game files', 5)
    report('the picker opens for a compressed game', bool(dialog))
    if dialog:
        edit = dialog
        for cls in ('ComboBoxEx32', 'ComboBox', 'Edit'):
            edit = user32.FindWindowExW(edit, None, cls, None) if edit else None
        if edit and type_name(edit, compressed):
            user32.PostMessageW(dialog, WM_COMMAND, IDOK, 0)
        deadline = time.time() + 15
        while user32.IsWindow(dialog) and time.time() < deadline:
            time.sleep(0.05)
        if user32.IsWindow(dialog):
            user32.PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0)
        layout = Layout(window)
        deadline = time.time() + 15
        while layout.text('compress') is None and time.time() < deadline:
            time.sleep(0.2)
        time.sleep(0.5)
        shot(window, 'picked_compressed')
        report('a compressed game picked on its own is listed, ready to send', layout.text('compress') == 'Send to Switch', str(layout.text('compress')))
    report('closes after picking a compressed game', finish(process, window))
    shutil.rmtree(alone, ignore_errors=True)


def walk_no_keys(tool, nsp, work):
    write_settings('--keyset=' + os.path.join(work, 'no such file.keys'))
    process, window = open_gui(tool, work, [nsp])
    if window:
        time.sleep(2.5)
        shot(window, 'no_keys')
        finish(process, window)
    write_settings()


def walk_themes(tool, keys, nsp):
    for name, env in [('light', {'HACBREWPACKLZ_GUI_THEME': 'light'}), ('dpi150', {'HACBREWPACKLZ_GUI_DPI': '144'})]:
        process, window = open_gui(tool, keys, [nsp], **env)
        if not window:
            report(f'{name}: opens', False)
            continue
        time.sleep(3)
        shot(window, name)
        scale = 1.5 if name == 'dpi150' else 1.0
        layout = Layout(window, scale)
        click(window, *layout.options())
        if wait_for_name(layout, 'done', 3):
            shot(window, f'{name}_options')
            click(window, *layout.middle('done'))
        finish(process, window)


def main():
    global shots, settings, layout_file
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    tool = os.path.abspath(sys.argv[1])
    keys = os.path.abspath(sys.argv[2])
    source = os.path.abspath(sys.argv[3])
    large = os.path.abspath(sys.argv[4])
    work_root = os.path.abspath(sys.argv[5])
    shots = os.path.abspath(sys.argv[6])
    extra = sys.argv[7:]

    os.makedirs(work_root, exist_ok=True)
    os.makedirs(shots, exist_ok=True)
    work = tempfile.mkdtemp(prefix='hbplz_gui_', dir=work_root)
    settings = os.path.join(work, 'settings.txt')
    layout_file = os.path.join(work, 'layout.txt')
    write_settings()
    nsp = os.path.join(work, 'A Test Game [0123456789ABCDEF].nsp')
    shutil.copyfile(source, nsp)
    try:
        walk_welcome(tool, keys)
        walk_empty(tool, keys)
        walk_search(tool, keys, os.path.dirname(os.path.dirname(large)))
        walk_dialog(tool, keys, nsp)
        walk_no_keys(tool, nsp, work)
        walk_titles(tool, keys, nsp, extra)
        walk_compress(tool, keys, nsp)
        walk_pick_compressed(tool, keys, work)
        walk_minimum(tool, keys, nsp)
        walk_themes(tool, keys, nsp)
        walk_stop(tool, keys, large, work)
    finally:
        shutil.rmtree(work, ignore_errors=True)

    print(f'{failures} failure(s)')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
