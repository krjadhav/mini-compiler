#include <stdio.h>

static int col[10];
static int place(int row) {
    if (row == 10) { return 1; }
    int count=0;
    int c=0;
    while (c < 10) {
        int j=0;
        while (j < row && col[j] != c && col[j]-c != row-j && c-col[j] != row-j) {
            j=j+1;
        }
        if (j == row) {
            col[row]=c;
            count=count+place(row+1);
        }
        c=c+1;
    }
    return count;
}
int main(void) { printf("%d\n", place(0));
}
