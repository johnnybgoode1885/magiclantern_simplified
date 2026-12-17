"""Extract ARM argument and result classes from GNU readelf DWARF output."""
import re

DIE = re.compile(r'^ <(\d+)><([0-9a-f]+)>: Abbrev Number: \d+(?: \(DW_TAG_(\w+)\))?', re.M)
TYPE = re.compile(r'DW_AT_type\s+: <0x([0-9a-f]+)>')
NAME = re.compile(r'DW_AT_name\s+: (?:\(.*?\): )?(\w+)\n')


def signatures(info, names, local):
    # Offsets are absolute within one object. Resolve typedefs in that
    # object only. A pointer class says nothing about the pointee layout.
    records = {}
    declarations = []
    for unit in info.split('  Compilation Unit @ offset ')[1:]:
        if not re.search(r'Pointer Size:\s+4\b', unit):
            raise ValueError('expected 32-bit ARM pointers')
        matches = list(DIE.finditer(unit))
        current = None
        for i, match in enumerate(matches):
            depth, offset, tag = match.groups()
            depth = int(depth)
            if current and depth <= level:
                current = None
            if not tag:
                continue
            if tag.endswith('_type') or tag == 'typedef' or tag == 'subprogram' or (
                    current and depth == level+1 and tag in ('formal_parameter','unspecified_parameters')):
                end = matches[i+1].start() if i+1 < len(matches) else len(unit)
                body = unit[match.end():end]
                ref = TYPE.search(body)
                ref = ref[1] if ref else None
                if tag == 'subprogram':
                    name = NAME.search(body)
                    if name and 'DW_AT_prototyped' in body and (name[1] in local or
                            (name[1] in names and 'DW_AT_external' in body)):
                        current = (name[1], ref, [])
                        declarations.append(current)
                        level = depth
                elif tag in ('formal_parameter','unspecified_parameters'):
                    current[2].append('...' if tag == 'unspecified_parameters' else ref)
                else:
                    records[offset] = tag, ref, body

    def resolve(ref):
        while ref and ref != '...':
            tag, target, body = records[ref]
            if tag in ('typedef','const_type','volatile_type','restrict_type','atomic_type'):
                ref = target
                continue
            if tag == 'pointer_type':
                return 'ptr'
            size = re.search(r'DW_AT_byte_size\s+: (\d+)', body)
            encoding = re.search(r'DW_AT_encoding\s+: (\d+)', body)
            kind = {2:'bool',4:'f',5:'i',6:'i',7:'u',8:'u'}.get(int(encoding[1]),tag) if encoding else tag
            return kind + (str(int(size[1])*8) if size else '?')
        return ref or 'void'

    for name, result, args in declarations:
        yield name, resolve(result), tuple(map(resolve,args))
