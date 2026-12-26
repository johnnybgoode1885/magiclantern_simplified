"""Gate the known ML portion of optimized 5D4 vendor PTP stacks.

GCC .ci files preserve static symbol identity and include post-inlining
stack sizes. Calls that leave the module have one fixed cost, OUTSIDE.
These limits are regression budgets, not DryOS guarantees.
"""
from collections import defaultdict
from pathlib import Path
import re
import sys

TASK = 4096         # Canon's PTP session task
LIMIT = 2560        # highest estimate allowed; the rest is for interrupts and surprises
# Canon above our handler 150, Canon reading a file 1400 (both from the stack saved
# after the overflow of 2026-12-26), ML core functions around a file call 330 (its call graph).
OUTSIDE = 150 + 1400 + 330
ENTRY_LIMIT = 192
PATH_LIMIT = LIMIT - OUTSIDE
HANDLERS = {'rawusb': {'rawusb_status', 'rawusb_dispatch'}, 'usbstor': {'usbstor_handle'}, 'mcp_usb': {'mcp_handler'}}
NO_FILES = {'mcp_handler'}      # its worker does all card work
FILE_CALL = re.compile(r'(FIO_|_FIO_|plat_fs_|get_file_size|read_entire_file|is_dir$|is_file$)')


def symbol(name):
    return name.rsplit(':', 1)[-1].split('.')[0]


def read_graph(text):
    sizes, edges = {}, defaultdict(set)
    for line in text.splitlines():
        if line.startswith('node:'):
            if 'shape : ellipse' in line:
                continue
            if 'shape : triangle' in line:
                sizes[line.split('"')[1]]=None
                continue
            node = re.fullmatch(r'node: \{ title: "([^"]+)" label: ".*\\n(\d+) bytes \(([^)]+)\)" \}', line)
            if not node:
                raise ValueError('unknown stack report format: '+line)
            name, size, kind = node.groups()
            if kind != 'static':
                raise ValueError('non-static stack usage: '+name)
            if name in sizes:
                raise ValueError('duplicate definition: '+name)
            sizes[name] = int(size)
        elif line.startswith('edge:'):
            edge = re.match(r'edge: \{ sourcename: "([^"]+)" targetname: "([^"]+)"',line)
            if not edge:
                raise ValueError('malformed call edge')
            edges[edge[1]].add(edge[2])
    return sizes, edges


def paths(sizes, edges, roots):
    # rawprobe_run_active defaults to this local function. A reloaded probe
    # has independent code and cannot be bounded by the bridge build.
    for root in roots:
        if symbol(root) in ('rawusb_dispatch','rawusb_status'):
            edges[root].update(n for n in sizes if symbol(n)=='rawprobe_measure')
    cache = {}
    def visit(name, parents):
        if sizes[name] is None:
            raise ValueError('unknown size on PTP path: '+name)
        if name in parents:
            raise ValueError('recursive PTP path: '+name)
        if name not in cache:
            cost, chain = max((visit(n,parents | {name}) for n in edges[name] if n in sizes),
                              default=(0,[]))
            cache[name] = sizes[name]+cost, [name]+chain
        return cache[name]
    return {name:visit(name,set()) for name in roots}


def reached(edges, root):
    seen, todo = {root: [root]}, [root]
    while todo:
        name = todo.pop()
        for n in edges[name]:
            if n not in seen:
                seen[n] = seen[name] + [n]
                todo.append(n)
    return seen


def check(files):
    graphs=[]
    for path in files:
        obj=path.with_suffix('.o')
        for report in (path,path.with_suffix('.su')):
            # A file with only tables has an empty size report.
            empty=not report.stat().st_size and (report==path or ' bytes (' in path.read_text())
            if empty or report.stat().st_mtime_ns < obj.stat().st_mtime_ns - 60_000_000_000:
                raise ValueError('empty or stale stack report: '+str(report))
        graphs.append(path.read_text())
    sizes,edges=read_graph('\n'.join(graphs))
    roots=[]
    for path in files:
        names=HANDLERS.get(path.stem)
        if not names: continue
        found=[n for n in sizes if symbol(n) in names]
        if not found:
            raise ValueError('missing PTP handler for '+path.name)
        roots.extend(found)
    if not roots:
        raise ValueError('no known PTP handler')
    roots.extend(n for n in sizes if symbol(n)=='keep_local_ptp_ui')
    for root,(total,chain) in paths(sizes,edges,roots).items():
        print(f'PTP {symbol(root)} entry {sizes[root]} B, known path {total} B, at most about {total+OUTSIDE} of {TASK}',
              ' -> '.join(map(symbol,chain)))
        if sizes[root]>ENTRY_LIMIT or total>PATH_LIMIT:
            raise ValueError(f'PTP stack budget exceeded ({ENTRY_LIMIT} entry, {PATH_LIMIT} path)')
        for name,chain in reached(edges,root).items() if symbol(root) in NO_FILES else ():
            if FILE_CALL.match(symbol(name)):
                raise ValueError('file access in the PTP task: '+' -> '.join(map(symbol,chain)))


if __name__ == '__main__':
    try:
        if not sys.argv[1:]:
            raise ValueError('supply optimized GCC call graphs')
        check([Path(arg) for arg in sys.argv[1:]])
    except (ValueError,OSError) as exc:
        sys.exit(str(exc))
