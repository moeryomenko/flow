#!/usr/bin/env python3
from pathlib import Path
import argparse
COUNTS=(1,3,4,8,29,30,33,64)
def generate():
 out=['// Generated literal oracles. No evaluator calls.','template<int N> struct literal_expression;']
 for n in COUNTS:
  expression='source'
  for i in range(n+1):
   expression=f'typename S::template domain<{i}>().transform_sender(value_tag(), {expression}, env)'
  for _ in range(2):
   expression=f'typename S::start_domain().transform_sender(start_tag(), {expression}, env)'
  out += [f'template<> struct literal_expression<{n}> {{',
   '  template<class S> static decltype(auto) call(const typename S::seed& source,',
   '                                             const typename S::environment& env)',
   f'      noexcept(noexcept({expression})) {{',f'    return {expression};','  }','};']
 return '\n'.join(out)+'\n'
if __name__=='__main__':
 p=argparse.ArgumentParser();p.add_argument('output',type=Path);p.add_argument('--check',action='store_true');a=p.parse_args()
 if a.check:
  if a.output.read_text()!=generate(): raise SystemExit('literal oracle differs')
 else:
  a.output.parent.mkdir(parents=True, exist_ok=True)
  a.output.write_text(generate())
