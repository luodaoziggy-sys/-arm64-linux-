#include <stdio.h>
#include "add.h"

int main(void)
{
    int a = DEFAULT_VALUE;
    int b = 20;

    int result = add(a, b);

    printf("result = %d\n", result);

    return 0;
}