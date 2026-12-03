#include <stdio.h>
#include "common.h"

#define ASIZE 8192
#define STEP   128


// BOOM L2/L1 uses a random replacement policy
// 2A streams ensure more conflicts than A+1,
// which usually work for Stack/LRU/FIFO
// replacement policies
//
//This conflicts can be considered capacity too
//Using only 15 Arrays to make sure code fits L2
//and avoid measuring L2->mem evictions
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
    f+=arr1[ind];
    f+=arr2[ind];
    f+=arr3[ind];
    f+=arr4[ind];
    f+=arr5[ind];
    f+=arr6[ind];
    f+=arr7[ind];
    f+=arr8[ind];
    f+=arr9[ind];
    f+=arr10[ind];
    f+=arr11[ind];
    f+=arr12[ind];
    f+=arr13[ind];
    f+=arr14[ind];
    f+=arr15[ind];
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
