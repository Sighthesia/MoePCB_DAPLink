#include "web_sequence.h"
#include <assert.h>
int main(void) {
    WebSequence s = {0};
    uint8_t a[50] = {2, 20, 0, 248}, rgb[18];
    assert(WebSequence_Start(&s, a));
    for (int i=0; i<3000; ++i) {
        assert(s.left == 3000-i);
        WebSequence_Tick(&s, rgb);
        if (!(i%40)) assert(rgb[0] == 64);
        if (i%40 == 20) assert(rgb[0] == 0);
        if (i%20 == 10) assert(rgb[0] == 32);
        for (int k=1;k<18;k++) assert(!rgb[k]);
    }
    assert(!s.left);
    a[0]=5; assert(!WebSequence_Start(&s, a));
    a[0]=4; a[1]=0; assert(!WebSequence_Start(&s, a));
    a[0]=0; a[1]=20; assert(WebSequence_Start(&s, a) && !s.left);
}
