#include <stdio.h>
#include "common.h"

#define ASIZE 8192
#define STEP   128


// BOOM L2 uses a random replacement policy
// 2A streams ensure more conflicts than A+1,
// which usually work for Stack/LRU/FIFO
// replacement policies
float arr1[ASIZE];
float arr2[ASIZE];
float arr3[ASIZE];
float arr4[ASIZE];
float arr5[ASIZE];
float arr6[ASIZE];
float arr7[ASIZE];
float arr8[ASIZE];
float arr9[ASIZE];
float arr10[ASIZE];
float arr11[ASIZE];
float arr12[ASIZE];
float arr13[ASIZE];
float arr14[ASIZE];
float arr15[ASIZE];

__attribute__ ((noinline)) 
float loop3(int zero) {
  float f = 0;
  for(int i = 0; i < ASIZE; i+=1) {
    int ind=i&(STEP-1);
    arr1[ind]=i;
    arr2[ind]=i;
    arr3[ind]=i;
    arr4[ind]=i;
    arr5[ind]=i;
    arr6[ind]=i;
    arr7[ind]=i;
    arr8[ind]=i;
    arr9[ind]=i;
    arr10[ind]=i;
    arr11[ind]=i;
    arr12[ind]=i;
    arr13[ind]=i;
    arr14[ind]=i;
    arr15[ind]=i;
    //f=f*f*f*f*f*f*f*f*f*f*f;
  }
  return f;
}

int main(int argc, char* argv[]) {
   argc&=10000;
   //loop0(argc);
   //loop1(argc);
   //loop2(argc);

   ROI_BEGIN(); 
   float f =loop3(argc);
   ROI_END();
   volatile float a = f;
}
