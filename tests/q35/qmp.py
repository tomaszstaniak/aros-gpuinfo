#!/usr/bin/env python3
"""Minimal QMP client for the q35 test: shot FILE | keys KEY... | type TEXT | click X Y | quit"""
import json
import socket
import sys
import time


def connect(path):
    s = socket.socket(socket.AF_UNIX)
    s.connect(path)
    f = s.makefile('rw')
    f.readline()
    command(f, 'qmp_capabilities')
    return s, f


def command(f, name, **args):
    f.write(json.dumps({'execute': name, 'arguments': args} if args else {'execute': name}) + '\n')
    f.flush()
    while True:
        r = json.loads(f.readline())
        if 'return' in r or 'error' in r:
            return r


SHIFTED = {':': 'semicolon', '+': 'equal', '"': 'apostrophe', '_': 'minus', '>': 'dot', '<': 'comma', '?': 'slash',
           '#': '3', '$': '4', '*': '8', '(': '9', ')': '0'}
PLAIN = {' ': 'spc', '\n': 'ret', '.': 'dot', ',': 'comma', '/': 'slash', '-': 'minus', '=': 'equal',
         ';': 'semicolon', "'": 'apostrophe'}


def key(f, combo):
    command(f, 'send-key', keys=[{'type': 'qcode', 'data': k} for k in combo])
    time.sleep(0.08)


def type_text(f, text):
    for ch in text:
        if ch in SHIFTED:
            key(f, ['shift', SHIFTED[ch]])
        elif ch in PLAIN:
            key(f, [PLAIN[ch]])
        elif ch.isupper():
            key(f, ['shift', ch.lower()])
        elif ch.isalnum():
            key(f, [ch])
        else:
            raise SystemExit('cannot type %r' % ch)


def click(f, x, y, w, h):
    ax, ay = int(x * 32767 / (w - 1)), int(y * 32767 / (h - 1))
    command(f, 'input-send-event', events=[{'type': 'abs', 'data': {'axis': 'x', 'value': ax}},
                                           {'type': 'abs', 'data': {'axis': 'y', 'value': ay}}])
    time.sleep(0.1)
    for down in (True, False):
        command(f, 'input-send-event', events=[{'type': 'btn', 'data': {'down': down, 'button': 'left'}}])
        time.sleep(0.1)


def main():
    _, f = connect(sys.argv[1])
    op, args = sys.argv[2], sys.argv[3:]
    if op == 'shot':
        print(command(f, 'screendump', filename=args[0]))
    elif op == 'keys':
        for k in args:
            key(f, k.split('-'))
    elif op == 'type':
        type_text(f, args[0])
    elif op == 'click':
        click(f, int(args[0]), int(args[1]), int(args[2]), int(args[3]))
    elif op == 'quit':
        print(command(f, 'quit'))


if __name__ == '__main__':
    main()
