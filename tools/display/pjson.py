"""pjson.py: edit presets.json from the command line and write it back compactly. usage: python3 pjson.py PRESET key=value ..."""
import json, os, sys
P = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'presets.json')
j = json.load(open(P))
if len(sys.argv) > 1:
    p = j['presets'][sys.argv[1]]
    for kv in sys.argv[2:]:
        k, v = kv.split('=', 1)
        if k.startswith('w'):
            p['w'][int(k[1:])] = float(v)
        else:
            p[k] = float(v) if k != 'label' else v
lines = ['{', '  "_doc": %s,' % json.dumps(j['_doc']), '  "order": %s,' % json.dumps(j['order']),
         '  "default": %s,' % json.dumps(j['default']), '  "presets": {']
ks = list(j['presets'])
for n, k in enumerate(ks):
    p = j['presets'][k]
    body = ', '.join('%s: %s' % (json.dumps(a), json.dumps(b)) for a, b in p.items())
    lines.append('    %s: {%s}%s' % (json.dumps(k), body, ',' if n < len(ks) - 1 else ''))
lines += ['  }', '}']
open(P, 'w').write('\n'.join(lines) + '\n')
print('\n'.join(lines[5:-2]))
