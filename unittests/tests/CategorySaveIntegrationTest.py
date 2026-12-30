#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""amule.conf keeps the categories as amuled holds them, numbered the same, through creations,
changes and deletions, and across a restart.

A change to one category writes only its own group once amule.conf holds the others. amule.conf
starts with an invalid group that amuled skips, so its numbers are not amuled's until the first
change saves them all; a change that wrote one group there would leave a category twice.
"""
import configparser
from pathlib import Path
import sys
import tempfile

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C, string, tag


def category(index, title, path, comment=''):
    return tag(C['EC_TAG_CATEGORY'], bytes([index]), 2, [
        string(C['EC_TAG_CATEGORY_PATH'], str(path)),
        string(C['EC_TAG_CATEGORY_COMMENT'], comment),
        tag(C['EC_TAG_CATEGORY_COLOR'], bytes(4), 4),
        tag(C['EC_TAG_CATEGORY_PRIO'], bytes(1), 2),
        string(C['EC_TAG_CATEGORY_TITLE'], title),
    ])


def saved(root):
    """The categories amule.conf holds, as (title, comment), and the Cat# groups past Count."""
    conf = configparser.ConfigParser(interpolation=None, strict=False)
    conf.optionxform = str
    conf.read(root / 'amule.conf', encoding='utf-8')
    # wxFileConfig writes the name of a group it adds as "Cat\#3".
    groups = {name.replace('\\', ''): conf[name] for name in conf.sections()}
    count = int(groups['General']['Count'])
    cats = [(groups[f'Cat#{i}']['Title'], groups[f'Cat#{i}'].get('Comment', ''))
            for i in range(1, count + 1)]
    extra = [name for name in groups if name.startswith('Cat#') and int(name[4:]) > count]
    return cats, extra


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-category-save-') as scratch:
        root = Path(scratch).resolve()
        for name in ('Incoming', 'Temp', 'cats'):
            (root / name).mkdir()
        folder = root / 'cats'
        (root / 'allowed-remote-dirs.dat').write_text(f'{root}\n')
        ports = free_ports(2, peer_index=1)
        # Cat#1 has no title: amuled skips it, so b is its category 1 and c its category 2.
        write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0, sections={
            'General': {'Count': 3},
            'Cat#1': {'Title': '', 'Incoming': folder / 'a'},
            'Cat#2': {'Title': 'b', 'Incoming': folder / 'b'},
            'Cat#3': {'Title': 'c', 'Incoming': folder / 'c'},
        })

        def call(what, op, tags):
            reply, answer = ec.call(C[op], tags)
            assert reply == C['EC_OP_NOOP'], (what, reply, answer)

        def expect(what, cats):
            got = saved(root)
            assert got == (cats, []), f'{what}: amule.conf holds {got}, expected {cats}'
            print(f'PASS: {what}')

        with running_daemon(binary, root, ports) as (_, ec):
            call('change b', 'EC_OP_UPDATE_CATEGORY', [category(1, 'b', folder / 'b', 'b1')])
            expect('the first change saves every category by amuled\'s numbers',
                   [('b', 'b1'), ('c', '')])
            call('create d', 'EC_OP_CREATE_CATEGORY', [category(0, 'd', folder / 'd')])
            call('create e', 'EC_OP_CREATE_CATEGORY', [category(0, 'e', folder / 'e')])
            call('change c', 'EC_OP_UPDATE_CATEGORY', [category(2, 'c', folder / 'c', 'c1')])
            expect('new and changed categories are saved',
                   [('b', 'b1'), ('c', 'c1'), ('d', ''), ('e', '')])
            call('delete b', 'EC_OP_DELETE_CATEGORY', [tag(C['EC_TAG_CATEGORY'], bytes([1]), 2)])
            expect('a deletion renumbers the categories after it',
                   [('c', 'c1'), ('d', ''), ('e', '')])
            call('create f', 'EC_OP_CREATE_CATEGORY', [category(0, 'f', folder / 'f')])
            call('change e', 'EC_OP_UPDATE_CATEGORY', [category(3, 'e', folder / 'e', 'e1')])
            expect('a category created and one changed after a deletion are saved',
                   [('c', 'c1'), ('d', ''), ('e', 'e1'), ('f', '')])

        with running_daemon(binary, root, ports) as (_, ec):
            call('change f', 'EC_OP_UPDATE_CATEGORY', [category(4, 'f', folder / 'f', 'f1')])
            expect('the categories survive a restart',
                   [('c', 'c1'), ('d', ''), ('e', 'e1'), ('f', 'f1')])


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))
