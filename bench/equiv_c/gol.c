#include <stdio.h>

int main(void) {
    int grid[1600];
    int pos=0;
    while (pos < 800) {
        grid[pos]=(pos*31%53)%2;
        pos=pos+1;
    }
    int src=0;
    int step=0;
    int alive=0;
    while (step < 20) {
        alive=0;
        pos=0;
        while (pos < 800) {
            int dx=-1;
            int n=0;
            while (dx <= 1) {
                int dy=-1;
                while (dy <= 1) {
                    if (dx != 0 || dy != 0) {
                        n=n+grid[src+(pos%40+40+dx)%40+40*((pos/40+20+dy)%20)];
                    }
                    dy=dy+1;
                }
                dx=dx+1;
            }
            int cell=0;
            if (n == 3 || (n == 2 && grid[src+pos] == 1)) { cell=1; }
            grid[800-src+pos]=cell;
            alive=alive+cell;
            pos=pos+1;
        }
        src=800-src;
        step=step+1;
    }
    printf("%d\n", alive);
}
