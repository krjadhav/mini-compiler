#include <stdio.h>

int main(void) {
    int marked[65536];
    int i=0;
    while (i < 65536) {
        marked[i]=0;
        i=i+1;
    }
    int count=0;
    i=2;
    while (i < 65536) {
        if (marked[i] == 0) {
            count=count+1;
            if (i <= 65535/i) {
                int j=i*i;
                while (j < 65536) {
                    marked[j]=1;
                    j=j+i;
                }
            }
        }
        i=i+1;
    }
    printf("%d\n", count);
}
