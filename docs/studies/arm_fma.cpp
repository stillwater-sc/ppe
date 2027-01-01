// Clock and FMA rate of one AArch64 core, without hardware counters.
//
// Companion to docs/studies/machine-balance.md. Not part of the CMake build:
//   g++ -O2 -std=c++20 -o arm_fma docs/studies/arm_fma.cpp
//   taskset -c 2 ./arm_fma
//
// The clock comes from a chain of dependent integer additions, each of which takes one cycle
// on the cores tested. The FMA rate is that of sixteen independent chains of 128-bit FMAs,
// divided by the clock. The clock is measured before and after, to show whether it changed.
#include <algorithm>
#include <chrono>
#include <cstdio>
using C=std::chrono::steady_clock;
template<class F> double med(F f){ double g[21]; for(double&x:g)x=f(); std::sort(g,g+21); return g[10]; }
int main(){
 auto clk=[]{ unsigned long k=300000,x=0; auto t=C::now();
  __asm__ volatile("1:\n .rept 100\n add %1,%1,#1\n .endr\n subs %0,%0,#1\n b.ne 1b\n":"+r"(k),"+r"(x)::"cc");
  return 3e7/std::chrono::duration<double>(C::now()-t).count()/1e9; };
 auto fma=[]{ unsigned long k=400000; auto t=C::now();
  __asm__ volatile("movi v30.2d,#0\n movi v31.2d,#0\n"
  "1:\n .rept 4\n"
  " fmla v0.2d,v30.2d,v31.2d\n fmla v1.2d,v30.2d,v31.2d\n fmla v2.2d,v30.2d,v31.2d\n fmla v3.2d,v30.2d,v31.2d\n"
  " fmla v4.2d,v30.2d,v31.2d\n fmla v5.2d,v30.2d,v31.2d\n fmla v6.2d,v30.2d,v31.2d\n fmla v7.2d,v30.2d,v31.2d\n"
  " fmla v16.2d,v30.2d,v31.2d\n fmla v17.2d,v30.2d,v31.2d\n fmla v18.2d,v30.2d,v31.2d\n fmla v19.2d,v30.2d,v31.2d\n"
  " fmla v20.2d,v30.2d,v31.2d\n fmla v21.2d,v30.2d,v31.2d\n fmla v22.2d,v30.2d,v31.2d\n fmla v23.2d,v30.2d,v31.2d\n"
  " .endr\n subs %0,%0,#1\n b.ne 1b\n":"+r"(k)::"cc","v0","v1","v2","v3","v4","v5","v6","v7","v16","v17","v18","v19","v20","v21","v22","v23","v30","v31");
  return 400000.0*64/std::chrono::duration<double>(C::now()-t).count()/1e9; };
 double a=med(clk), f=med(fma), b=med(clk); printf("clock_ghz,%.4f,%.4f,fma_per_cycle,%.3f\n",a,b,f/((a+b)/2)); }
