"""Open the desktop app without a console, including graphical first-run setup."""
from pathlib import Path
import importlib
import queue
import subprocess
import sys
import threading
import tkinter as tk
from tkinter import ttk

ROOT = Path(__file__).resolve().parent
DEPS = ROOT / '.deps'
sys.path.insert(0, str(DEPS))
root = tk.Tk()
root.title('Rehab Glove')
root.geometry('540x230')
root.configure(bg='#f1f5f9')
ttk.Label(root, text='Rehab Glove', font=('Segoe UI',24,'bold')).pack(pady=(28,12))
status = tk.StringVar(value='Preparing your glove control window…')
ttk.Label(root,textvariable=status,wraplength=490).pack(pady=8)
progress = ttk.Progressbar(root,mode='indeterminate',length=440)
progress.pack(pady=12)
events = queue.Queue()


def prepare():
    try:
        try:
            import flask, serial
        except ImportError:
            events.put(('status','First-time setup: downloading app components. Please keep internet connected.'))
            python = Path(sys.executable).with_name('python.exe') if sys.platform=='win32' else Path(sys.executable)
            flags = subprocess.CREATE_NO_WINDOW if sys.platform=='win32' else 0
            result = subprocess.run([str(python),'-m','pip','install','--upgrade','--target',str(DEPS),'-r',str(ROOT/'requirements.txt')],
                                    capture_output=True,text=True,creationflags=flags)
            if result.returncode:
                raise RuntimeError('Setup could not finish. Check your internet connection, then press Retry.')
            importlib.invalidate_caches()
            import flask, serial
        events.put(('ready',None))
    except Exception as exc:
        events.put(('error',str(exc)))


def begin():
    retry.pack_forget()
    progress.start()
    threading.Thread(target=prepare,daemon=True).start()


def poll():
    try:
        kind,value=events.get_nowait()
        if kind=='ready':
            progress.stop()
            for child in root.winfo_children(): child.destroy()
            try:
                from desktop import GloveWindow
                GloveWindow(root)
            except Exception as exc:
                ttk.Label(root,text='The app could not open: '+str(exc),wraplength=490).pack(padx=20,pady=30)
            return
        if kind=='error':
            progress.stop()
            status.set(value)
            retry.pack()
        else:
            status.set(value)
    except queue.Empty:
        pass
    root.after(100,poll)


retry=ttk.Button(root,text='Retry setup',command=begin)
begin()
poll()
root.mainloop()
