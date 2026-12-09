#include <stdio.h>

int main(void) {
    int py=0;
    int total=0;
    while (py < 128) {
        int px=0;
        while (px < 192) {
            int x=0;
            int y=0;
            int iter=0;
            while (iter < 96 && x*x+y*y <= 4194304) {
                int next=(x*x-y*y)/1024+px*16-2048;
                y=x*y/512+py*16-1024;
                x=next;
                iter=iter+1;
            }
            total=total+iter;
            px=px+1;
        }
        py=py+1;
    }
    printf("%d\n", total);
}
