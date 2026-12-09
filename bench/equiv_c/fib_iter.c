#include <stdio.h>

int main(void) {
    int i=0;
    int a=0;
    int b=1;
    while (i < 4000000) {
        int next=a+b;
        a=b;
        b=next;
        i=i+1;
    }
    printf("%d\n", a);
}
