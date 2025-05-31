
////-------------------------- END-OF-HEADER -----------------------------

////File    : main.c
////Purpose : Generic application start

////*/

#include <stdint.h>
#include <stdio.h>
#include <stddef.h>

//#include "test_common.h"
#include "gpio.h"




int main(void) {
  int i;

  for (i = 0; i < 100; i++) {
    printf("Hello World %d!\n", i);
  }
  do {
    i++;
  } while (1);
}

/*************************** End of file ****************************/
