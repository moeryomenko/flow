#!/usr/bin/env python3
"""Independent literal nested expressions, never an evaluator implementation."""
from pathlib import Path
import argparse
COUNTS=(1,4,30,33,64)
def generate():
 out=['// Generated independent literal oracles. No production evaluator calls.',
      'template<int N> struct literal_calls;']
 for n in COUNTS:
  expression='source'
  for i in range(n+1):
   expression=f'typename C::template domain<{i}>().transform_sender(typename C::value_tag(), {expression}, env)'
  for _ in range(2):
   expression=f'typename C::start_domain().transform_sender(typename C::start_tag(), {expression}, env)'
  out += [f'template<> struct literal_calls<{n}> {{',
          '  template<class C> static decltype(auto) call(typename C::seed& source, const typename C::environment& env)',
          f'      noexcept(noexcept({expression})) {{',f'    return {expression};','  }','};']
 return '\n'.join(out)+'\n'
if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('output',type=Path);p.add_argument('--check',action='store_true');a=p.parse_args()
 if a.check:
  if a.output.read_text()!=generate(): raise SystemExit('literal generation differs')
 else:
  a.output.parent.mkdir(parents=True,exist_ok=True);a.output.write_text(generate())
