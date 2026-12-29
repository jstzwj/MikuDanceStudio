"""Drive private MMD 9.32 and MikuDanceStudio copies through Win32 controls."""

import ctypes
import shutil
import subprocess
import time

import win32con as win
import win32gui as gui
import win32process


def prepare(exe, data, source, destination, size):
    """Stage a clean, non-MME application without changing the user's settings."""
    destination.mkdir()
    runtime = destination / "Data"
    runtime.mkdir()
    for file in ["color.txt", *(f"toon{i:02}.bmp" for i in range(1, 11))]:
        shutil.copyfile(data / file, runtime / file)
    shutil.copyfile(source, runtime / "MMDxShow.dll")
    shutil.copyfile(exe, destination / exe.name)
    (destination / "UserFile").mkdir()
    # Keep the order used by SaveWindowSettings in wndproc.cpp.
    values = [
        32, 32, 1280, 800, 0, *size, 300, 1, 0,  # main window, output, sidebar, English, docked
        0, 92, 69, 786, 519, 1, 1,              # floating window and interpolation
        *(["UserFile"] * 6), 1, 0, 100,         # folders and volume
        1, 300 / 1280, 1, "UserFile", 1, 0, 1, 0,  # sidebar, background, menu flags
    ]
    (runtime / "mmconfig.ini").write_text("".join(f"{v}\n" for v in values), encoding="ascii")
    return destination / exe.name


def send(window, message, wparam=0, lparam=0):
    # During D3D initialization and PMM reload the GUI can legitimately spend
    # several seconds without pumping messages.
    result = gui.SendMessageTimeout(window, message, wparam, lparam, win.SMTO_BLOCK, 60000)[1]
    return ctypes.c_ssize_t(result).value


def read(window):
    text = ctypes.create_unicode_buffer(512)
    send(window, win.WM_GETTEXT, len(text), ctypes.addressof(text))
    return text.value.strip()


def write(window, value):
    text = ctypes.create_unicode_buffer(str(value))
    if not send(window, win.WM_SETTEXT, 0, ctypes.addressof(text)):
        raise RuntimeError(f"cannot set {value!r} on control {gui.GetDlgCtrlID(window)}")


def combo_labels(combo):
    labels = []
    for index in range(send(combo, win.CB_GETCOUNT)):
        length = send(combo, win.CB_GETLBTEXTLEN, index)
        if length < 0:
            raise RuntimeError(f"missing combo row {index}")
        text = ctypes.create_unicode_buffer(length + 1)
        if send(combo, win.CB_GETLBTEXT, index, ctypes.addressof(text)) < 0:
            raise RuntimeError(f"cannot read combo row {index}")
        labels.append(text.value)
    return labels


def choose(combo, index):
    if send(combo, win.CB_SETCURSEL, index) != index:
        raise RuntimeError(f"cannot select combo row {index}")
    # Programmatic selection does not notify the dialog.
    command = gui.GetDlgCtrlID(combo) | (win.CBN_SELCHANGE << 16)
    send(gui.GetParent(combo), win.WM_COMMAND, command, combo)


def children(parent):
    items = []
    gui.EnumChildWindows(parent, lambda hwnd, _: items.append(hwnd), None)
    return items


def item(parent, identifier):
    window = gui.GetDlgItem(parent, identifier)
    if not window:
        raise RuntimeError(f"missing control {identifier}")
    return window


class Application:
    def __init__(self, exe):
        self.process = subprocess.Popen([str(exe)], cwd=exe.parent)
        self.main = None

    def __enter__(self):
        try:
            self.main = self.wait("main window", lambda: self.window("Polygon Movie Maker"))
            self.wait("camera panel", lambda: gui.GetDlgItem(self.main, 452))
            send(self.main, win.WM_NULL)
            return self
        except BaseException:
            self.close()
            raise

    def __exit__(self, kind, value, trace):
        self.close()
        if kind is None and self.process.returncode:
            raise RuntimeError(f"unclean GUI exit ({self.process.returncode})")

    def windows(self):
        result = []

        def visit(hwnd, _):
            try:
                if win32process.GetWindowThreadProcessId(hwnd)[1] == self.process.pid:
                    result.append(hwnd)
            except gui.error as error:
                if error.winerror != 1400:
                    raise
        gui.EnumWindows(visit, None)
        return result

    def window(self, name):
        return next((h for h in self.windows() if gui.GetClassName(h) == name
                     and gui.IsWindowVisible(h)), None)

    def describe(self):
        result = []
        for h in self.windows():
            if not gui.IsWindowVisible(h):
                continue
            result.append((gui.GetClassName(h), gui.GetWindowText(h)))
            if gui.GetClassName(h) == "#32770":
                result.extend((gui.GetDlgCtrlID(c), gui.GetClassName(c), read(c)[:128])
                              for c in children(h) if gui.IsWindowVisible(c)
                              and gui.GetClassName(c) in ("Edit", "Button", "Static", "ComboBox"))
        return result

    def wait(self, label, condition, timeout=60):
        end = time.monotonic() + timeout
        while self.process.poll() is None:
            try:
                if result := condition():
                    return result
            except gui.error as error:
                if error.winerror not in (1400, 1421):
                    raise
            if time.monotonic() > end:
                raise TimeoutError(f"{label}: {self.describe()}")
            time.sleep(.05)
        raise RuntimeError(f"application exited ({self.process.returncode}) during {label}")

    def close(self):
        if self.process.poll() is not None:
            return
        try:
            if self.main and gui.IsWindow(self.main):
                gui.PostMessage(self.main, win.WM_CLOSE, 0, 0)
                self.process.wait(timeout=12)
        except (subprocess.TimeoutExpired, gui.error):
            pass
        finally:
            if self.process.poll() is None:
                self.process.terminate()
                self.process.wait(timeout=10)

    def menu(self, command):
        state = gui.GetMenuState(gui.GetMenu(self.main), command, win.MF_BYCOMMAND)
        if state < 0 or state & (win.MF_GRAYED | win.MF_DISABLED):
            raise RuntimeError(f"unavailable menu command {command}: {state}")
        return bool(state & win.MF_CHECKED)

    def command(self, command):
        self.menu(command)
        gui.PostMessage(self.main, win.WM_COMMAND, command, 0)

    def click(self, control):
        child = item(self.main, control)
        if not gui.IsWindowEnabled(child):
            raise RuntimeError(f"control {control} disabled")
        gui.PostMessage(child, win.BM_CLICK, 0, 0)

    def edit(self, control, value):
        field = item(self.main, control)
        write(field, value)
        send(field, win.WM_KEYDOWN, win.VK_RETURN, 1)

    def file(self, command, path, *, button=False):
        (self.click if button else self.command)(command)
        dialog = self.wait(f"file dialog {command}", lambda: self.window("#32770"))
        self.submit_path(dialog, path)
        self.wait(f"accept path {path}", lambda: not gui.IsWindow(dialog))

    def submit_path(self, dialog, path):
        def name_edit():
            return next((c for c in children(dialog) if gui.GetClassName(c) == "Edit"
                         and gui.IsWindowVisible(c) and gui.GetDlgCtrlID(c) in (1148, 1001)), None)

        edit = self.wait("filename edit", name_edit, 15)
        write(edit, path)
        gui.PostMessage(item(dialog, 1), win.BM_CLICK, 0, 0)
