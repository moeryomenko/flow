"""Finite-state reachability, projected to blocking predicates. Python 3.10+."""
from collections import deque


# Each of two readers and two writers can start again after completion.
# i idle, p about to compare (also after wake), b blocked, l must relock.
# Symmetry within a role removes thread identity. Signed a = pending async
# writers (+) or readers (-). Count up to two, retaining the homogeneous FIFO
# property. Callbacks after unlinking have no further queue effect.
def canonical(w):
    return ''.join(sorted(w[:2])+sorted(w[2:]))

def edges(state,k,bug):
    n,closed,r,a,w=state
    def transition(label,m,pend,threads=w,closing=False,arm='-'):
        z=closed or closing
        reg=arm if arm!='-' else r
        # A successful immediate refill publishes at final size and again
        # on retirement. In a stable full ring neither call enables W.
        publish = closing or m!=n or 'refill' in label
        if bug=='omit-deposit' and m>n:
            publish=False
        if bug=='omit-retire' and m<n:
            publish=False
        if publish and reg!='-' and (z or (m>0 if reg=='R' else m<k)):
            if not (bug=='omit-close' and closing):
                if bug!='omit-notify':
                    threads=threads.replace('b','p',1 if bug=='one' else -1)
                reg='-'
        return label,(m,z,reg,pend,canonical(threads))

    def action(role,threads,is_async):
        prefix='async ' if is_async else 'sync '
        if role=='W':
            if a<0:
                yield transition(prefix+'handoff',n,a+1,threads)
            else:
                yield transition(prefix+'deposit',n+1,a,threads)
        else:
            # Includes a throwing pop. Fail zero or more producer moves,
            # then refill successfully, or exhaust all producers.
            for failed in range(a):
                yield transition(prefix+f'refill after {failed} failures',n,a-failed-1,threads)
            yield transition(prefix+'retire',n-1,0,threads)

    if not closed:
        yield transition('close',n,0,closing=True)
        if a:
            yield transition('cancel waiting',n,a-(1 if a>0 else -1))
    # Pre-stop, a late stop, repeated close, rejected try_* and failed
    # insertion without a claim are projection self-loops.
    for i,phase in enumerate(w):
        if i%2 and w[i-1]==phase:
            continue
        role='R' if i<2 else 'W'
        def set_phase(ch):
            return w[:i]+ch+w[i+1:]
        if phase=='p':
            same=r==role
            yield role+(' park' if same else ' return'),(n,closed,r,a,canonical(set_phase('b' if same else 'l')))
        elif phase in 'il':
            if not closed and (n==0 if role=='R' else n==k):
                yield transition(role+' arm',n,a,set_phase('p'),arm=role)
            elif (role=='R' and n) or (role=='W' and not closed):
                yield from action(role,set_phase('i'),False)
            elif phase=='l':
                yield transition(role+' closed',n,a,set_phase('i'))

    for role in 'RW':
        if not closed and (n==0 if role=='R' else n==k):
            if abs(a)<2:
                yield transition('queue async '+role,n,a+(-1 if role=='R' else 1))
        elif (role=='R' and n) or (role=='W' and not closed):
            yield from action(role,w,True)
            if not a:
                yield transition('try '+role,n+(-1 if role=='R' else 1),0)

def violation(s,k):
    n,z,r,a,w=s
    if not (0<=n<=k and (not a or (not z and (n==0 if a<0 else n==k)))):
        return 'invalid ring or async queue'
    if r!='-' and (z or (n>0 if r=='R' else n<k)):
        return 'stale armed predicate'
    for i,x in enumerate(w):
        if x=='b' and (z or (n>0 if i<2 else n<k)):
            return 'blocked despite progress'
        if x=='b' and r!=('R' if i<2 else 'W'):
            return 'uncovered sleeper'

def explore(k,bug=''):
    start=(0,False,'-',0,'iiii')
    parent={start:None}
    todo=deque([start])
    count=0
    while todo:
        s=todo.popleft()
        why=violation(s,k)
        if why:
            trace=[]
            while parent[s]:
                s,label=parent[s]
                trace.append(label)
            print(k,bug,why,' -> '.join(reversed(trace)))
            if not bug:
                raise RuntimeError('counterexample')
            return
        for label,t in edges(s,k,bug):
            count+=1
            if t not in parent:
                parent[t]=(s,label)
                todo.append(t)
    if bug:
        raise RuntimeError('undetected mutation '+bug)
    print(f'K={k}: {len(parent)} states, {count} edges, OK')

if __name__=='__main__':
    for k in (1,2,3):
        explore(k)
    for bug in ('one','omit-close','omit-notify','omit-deposit','omit-retire'):
        explore(1,bug)
