"""Embed the SD sample TXT files in the standalone SD provisioning image."""
import json
from pathlib import Path
import sys

source, output = map(Path, sys.argv[1:])
files = json.loads(source.read_text(encoding='utf-8'))
if not files:
    raise SystemExit('No Anki samples found')
lines = ['/* Generated from debug/t_sd/anki_samples.json; do not edit. */',
         '#pragma once', '#include <stddef.h>']
for index, entry in enumerate(files):
    data = entry['content'].encode('utf-8')
    data.decode('utf-8-sig')
    lines.append(f'static const unsigned char sample_{index}[] = {{')
    lines.extend('    ' + ','.join(str(b) for b in data[i:i+24]) + ','
                 for i in range(0, len(data), 24))
    lines.append('};')
lines.append('static const struct { const char *path; const unsigned char *data; size_t size; } anki_samples[] = {')
for index, entry in enumerate(files):
    name = json.dumps(entry['path'], ensure_ascii=False)
    lines.append(f'    {{{name}, sample_{index}, sizeof(sample_{index})}},')
lines.append('};')
legacy = json.loads(Path(__file__).with_name('legacy_anki_samples.json').read_text(encoding='ascii'))
# Early provisioning used the FatFS CP437 API before UTF-8 was enabled.
# Match those exact filename variants as well as the correctly encoded paths.
legacy += [dict(entry, path=entry['path'].encode('utf-8').decode('cp437'))
           for entry in list(legacy)]
lines.append('static const struct { const char *path; size_t size; uint32_t hash; } legacy_samples[] = {')
for entry in legacy:
    name = json.dumps(entry['path'], ensure_ascii=False)
    lines.append(f'    {{{name}, {entry["size"]}, UINT32_C({entry["hash"]})}},')
lines.append('};')
output.write_text('\n'.join(lines) + '\n', encoding='utf-8')
