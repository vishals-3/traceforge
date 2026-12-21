#undef NDEBUG
#include "traceforge/tsdb.hpp"
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace traceforge;
int main(){
 // Gorilla roundtrip incl. irregular ts, repeats, negatives
 std::vector<Point> p; int64_t ts=1700000000000LL;
 for(int i=0;i<1000;i++){ts+=15000+(i%7)*1000-3000; p.push_back({ts, 50+10*std::sin(i*0.1)+(i%13==0?0:0.001*i)});}
 auto c=Chunk::encode(p); auto d=c.decode(); assert(d.size()==p.size());
 for(size_t i=0;i<p.size();i++){assert(d[i].ts==p[i].ts); assert(d[i].v==p[i].v);}
 printf("gorilla bytes/pt=%.2f\n",c.bytes_per_point()); assert(c.bytes_per_point()<16);
 DB db(128);
 for(int i=0;i<1000;i++)assert(db.append({{"job","api"},{"instance","a"}},i*15000,100.0+i));
 for(int i=0;i<100;i++)assert(db.append({{"job","api"},{"instance","b"}},i*15000,1.0));
 for(int i=0;i<100;i++)assert(db.append({{"job","db"},{"instance","a"}},i*15000,2.0));
 assert(db.select({{"job","api"}}).size()==2);
 assert(db.select({{"job","api"},{"instance","a"}}).size()==1);
 assert(db.select({{"job","nope"}}).empty());
 auto id=db.select({{"job","api"},{"instance","a"}})[0];
 auto a=db.aggregate(id,0,999*15000); assert(a.count==1000&&a.min==100&&a.max==1099);
 assert(std::abs(db.rate(id,0,999*15000)-1.0/15)<1e-9);
 // counter reset
 DB db2; db2.append({{"m","c"}},0,10);db2.append({{"m","c"}},10000,20);db2.append({{"m","c"}},20000,5);db2.append({{"m","c"}},30000,15);
 assert(std::abs(db2.rate(0,0,30000)-25.0/30)<1e-9);
 // out-of-order in head + duplicate overwrite + sealed rejection
 DB db3(4); for(int i=0;i<4;i++)db3.append({{"m","x"}},i*10,i);
 assert(!db3.append({{"m","x"}},5,99));
 assert(db3.append({{"m","x"}},50,5)); assert(db3.append({{"m","x"}},45,4.5)); assert(db3.append({{"m","x"}},50,55));
 auto q=db3.query(0,0,100); assert(q.size()==6&&q[4].v==4.5&&q[5].v==55);
 // downsample + retention + persistence
 auto ds=db.downsample(id,0,999*15000,60000); assert(ds.size()==250);
 assert(db.save("/tmp/traceforge.db")); DB db4; assert(db4.load("/tmp/traceforge.db"));
 assert(db4.series_count()==3); auto id4=db4.select({{"job","api"},{"instance","a"}})[0];
 assert(db4.aggregate(id4,0,999*15000).count==1000);
 size_t dropped=db.expire(500*15000); assert(dropped>0);
 printf("all tests pass\n"); return 0;
}
