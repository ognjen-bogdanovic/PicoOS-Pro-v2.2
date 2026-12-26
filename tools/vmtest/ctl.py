#!/usr/bin/env python3
"""Drive a QEMU VM over its HMP socket (default /tmp/pt/wl.sock).
args: shot:NAME click:X,Y dbl:X,Y key:K type:TEXT sleep:S wheel:N
Screenshots go to /tmp/pt/NAME.png (OCR text is printed)."""
import os, socket, subprocess, sys, time
SOCK = os.environ.get('VMSOCK', '/tmp/pt/wl.sock')
s = socket.socket(socket.AF_UNIX); s.connect(SOCK); s.settimeout(0.3)
def mon(c, w=0.05):
    s.sendall((c + '\n').encode()); time.sleep(w); out = b''
    while True:
        try: b = s.recv(65536)
        except Exception: break
        if not b: break
        out += b
        if b'(qemu) ' in out[-16:]: break
    return out
mon('', 0.2)
def move(x, y):
    for _ in range(30): mon('mouse_move -80 -80', 0.01)
    while x or y:
        a = max(-80, min(80, x)); b = max(-80, min(80, y))
        mon('mouse_move %d %d' % (a, b), 0.01); x -= a; y -= b
    time.sleep(0.15)
KM = {' ': 'spc', '.': 'dot', '-': 'minus', '/': 'slash', '*': 'asterisk', '+': 'kp_add',
      '=': 'equal', ',': 'comma', ':': 'shift-semicolon', '\\': 'backslash', '&': 'shift-7',
      '_': 'shift-minus', '"': 'shift-apostrophe', '>': 'shift-dot', '<': 'shift-comma',
      '%': 'shift-5', '?': 'shift-slash', '(': 'shift-9', ')': 'shift-0', '|': 'shift-backslash', '!': 'shift-1'}
for a in sys.argv[1:]:
    cmd, _, arg = a.partition(':')
    if cmd == 'shot':
        p = '/tmp/pt/%s.ppm' % arg; mon('screendump ' + p, 0.6)
        from PIL import Image
        Image.open(p).save('/tmp/pt/%s.png' % arg); os.remove(p)
        t = subprocess.run(['tesseract', '/tmp/pt/%s.png' % arg, '-', '--psm', '3'],
                           capture_output=True, text=True).stdout
        print(arg, '|', ' '.join(t.split()))
    elif cmd in ('click', 'dbl'):
        x, y = map(int, arg.split(',')); move(x, y)
        for _ in range(2 if cmd == 'dbl' else 1):
            mon('mouse_button 1', 0.03); mon('mouse_button 0', 0.03)
        time.sleep(0.3)
    elif cmd == 'sclick':                     # a held click (desktop busy with a window)
        x, y = map(int, arg.split(',')); move(x, y); time.sleep(0.2)
        mon('mouse_button 1', 0.15); mon('mouse_button 0', 0.15); time.sleep(0.3)
    elif cmd == 'move':
        x, y = map(int, arg.split(',')); move(x, y); time.sleep(0.3)
    elif cmd == 'srclick':                    # a held right click for windowed apps
        x, y = map(int, arg.split(',')); move(x, y); time.sleep(0.2)
        mon('mouse_button 2', 0.15); mon('mouse_button 0', 0.15); time.sleep(0.3)
    elif cmd == 'rclick':
        x, y = map(int, arg.split(',')); move(x, y)
        mon('mouse_button 2', 0.08); mon('mouse_button 0', 0.08); time.sleep(0.3)
    elif cmd == 'sdbl':                       # a slower double click for windowed apps
        x, y = map(int, arg.split(',')); move(x, y)
        for _ in range(2): mon('mouse_button 1', 0.08); mon('mouse_button 0', 0.08)
        time.sleep(0.3)
    elif cmd == 'key': mon('sendkey %s 10' % arg, 0.15)
    elif cmd == 'type':
        for ch in arg:
            k = KM.get(ch, 'shift-' + ch.lower() if ch.isupper() else ch)
            mon('sendkey %s 10' % k, 0.12)
    elif cmd == 'drag':                       # drag:X1,Y1,X2,Y2 with the left button held
        x1, y1, x2, y2 = map(int, arg.split(',')); move(x1, y1); time.sleep(0.2)
        mon('mouse_button 1', 0.15)
        for i in range(1, 11): move(x1 + (x2 - x1) * i // 10, y1 + (y2 - y1) * i // 10); time.sleep(0.05)
        mon('mouse_button 0', 0.15); time.sleep(0.3)
    elif cmd == 'wheel': mon('mouse_move 0 0 %s' % arg, 0.1)
    elif cmd == 'sleep': time.sleep(float(arg))
