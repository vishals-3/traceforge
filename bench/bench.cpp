
#include "traceforge/tsdb.hpp"
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
using namespace traceforge;
int main(){
 for(auto mode:{0,1}){
  DB db(256); std::mt19937_64 rng(7); auto t0=std::chrono::steady_clock::now();
  int S=100,N=10000;
  for(int s=0;s<S;s++)for(int i=0;i<N;i++){
    double v=mode==0?50+10*std::sin(i*0.01+s):(double)(rng()%1000000)/100.0;
    db.append({{"job","api"},{"instance",std::to_string(s)}},(int64_t)i*15000,v);}
  auto t1=std::chrono::steady_clock::now();
  double secs=std::chrono::duration<double>(t1-t0).count();
  printf("%s: %d pts, %.0f appends/s, sealed %.2f bytes/pt (raw 16)\n",mode?"random":"smooth",S*N,S*N/secs,(double)db.stored_bytes()/db.sealed_points());
  t0=std::chrono::steady_clock::now(); double sum=0;
  for(int s=0;s<S;s++)sum+=db.aggregate(s,0,(int64_t)N*15000).avg();
  t1=std::chrono::steady_clock::now();
  printf("  full-range agg x%d: %.1f ms (checksum %.1f)\n",S,std::chrono::duration<double,std::milli>(t1-t0).count(),sum);
 } return 0;
}
