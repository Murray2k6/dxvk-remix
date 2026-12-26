"""Puts the settings of each game in games/ into the library. usage: pack_games.py OUT.inc FILE.conf..."""
import os, sys

lines = []
for path in sys.argv[2:]:
    with open(path, encoding='utf-8') as f:
        settings = [line.split('#')[0].strip() for line in f]
    settings = [s for s in settings if s]
    for s in settings:
        if '=' not in s or '"' in s or '\\' in s:
            sys.exit(f'{path}: not a setting: {s}')
    # The names of the file are the IDs of the games that it is for.
    for game in os.path.basename(path)[:-len('.conf')].split('+'):
        lines.append('{ "' + game + '", "' + ''.join(s + '\\n' for s in settings) + '" },\n')
with open(sys.argv[1], 'w', encoding='utf-8', newline='\n') as f:
    f.write('// Written by tools/pack_games.py.\n' + ''.join(lines))
