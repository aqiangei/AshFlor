#pragma once
#include <cmath>
namespace flix {
// Local gesture only. No account flags, penalties or server-side decisions.
struct RespawnPress {
    double last=-10, x=0, y=0, start=-1;
    int repeats=0;
    bool confirm=false;
    void observe(double now, double px, double py) {
        if (now-last>0.4 || std::abs(px-x)>6 || std::abs(py-y)>6) {
            repeats=0; x=px; y=py;
        }
        last=now;
        if(repeats<4) ++repeats;
    }
    void onDeath() { start=-1; confirm=false; }
    bool accept(double now, bool pressed, bool down, bool inside) {
        if(!inside || (!down && !pressed)) {start=-1; return false;}
        if(pressed) {
            if(repeats>=4) confirm=true;
            if(!confirm) return true;
            start=now;
        }
        if(start<0 || !down || now-start<0.5) return false;
        start=-1;
        return true;
    }
};
}
