"""Run after drawing terrain. Retain the authored object layers verbatim."""
from pathlib import Path
from collections import deque
from math import floor,ceil
import json


def neighbours(x,y):
    return ((x+1,y),(x-1,y),(x,y+1),(x,y-1))


def ensure_access(path):
    data=json.loads(path.read_bytes())
    walls=data['layers'][1]['data']
    free={(i%100,i//100) for i,g in enumerate(walls) if not g}
    def link(x,y):
        queue=deque([(x,y)])
        prev={(x,y):None}
        while queue:
            pt=queue.popleft()
            if pt in free:
                while pt:
                    free.add(pt)
                    pt=prev[pt]
                return
            for a,b in neighbours(*pt):
                if 0<a<99 and 0<b<99 and (a,b) not in prev:
                    prev[a,b]=pt
                    queue.append((a,b))
        raise ValueError((x,y))
    count=0
    for o in data['layers'][2]['objects']:
        x,y,w,h=[o[k]/256 for k in ('x','y','width','height')]
        x1,y1=x+w,y+h
        sample=[(i,j) for j in range(max(1,floor(y)),min(99,ceil(y1))) for i in range(max(1,floor(x)),min(99,ceil(x1)))
                if min(x1,i+1)-max(x,i)>.04 and min(y1,j+1)-max(y,j)>.04]
        if not sample:sample=[(min(98,max(1,int(x+w/2))),min(98,max(1,int(y+h/2))))]
        if not any(a in free for a in sample) or 'polygon' in o:
            mid=min(sample,key=lambda a:(a[0]+.5-x-w/2)**2+(a[1]+.5-y-h/2)**2)
            link(*mid)
            for a,b in neighbours(*mid):
                if 0<a<99 and 0<b<99:free.add((a,b))
            count+=1
        assert any(a in free for a in sample)
    # Support wide bodies at the approaches to small encounters. A broad
    # connection has at least one floor cell either side of its centreline.
    if path.stem.startswith('veil_'):
        for x,y in sorted(free):
            horiz = (x-1,y) in free or (x+1,y) in free
            vert = (x,y-1) in free or (x,y+1) in free
            if not (horiz and vert):
                for i,j in neighbours(x,y):
                    if 0<i<99 and 0<j<99:free.add((i,j))
        for _ in range(3):
            free.update({(i,j) for i in range(1,99) for j in range(1,99)
                         if (i,j) not in free and sum(pt in free for pt in neighbours(i,j))>=3})
    first=next(iter(free))
    todo=[first];seen={first}
    while todo:
        for a in neighbours(*todo.pop()):
            if a in free and a not in seen:seen.add(a);todo.append(a)
    assert seen==free,(path,len(free-seen))
    for a,b in free:walls[b*100+a]=0
    print(path.stem,len(free),count)
    path.write_bytes(json.dumps(data,ensure_ascii=False,separators=(',',':')).encode()+b'\n')


if __name__=='__main__':
    for path in sorted((Path(__file__).resolve().parents[1]/'maps').glob('*.tmj')):
        if path.stem.startswith(('veil_', 'bio', 'jurassic')):ensure_access(path)
