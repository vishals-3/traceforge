
#pragma once
// traceforge: Gorilla-compressed time-series DB core (header-only C++17)
// Delta-of-delta timestamps + XOR values (Facebook Gorilla), label inverted
// index, chunk sealing, counter rate with reset handling, downsampling,
// retention, binary persistence. Single-threaded by design; see ARCHITECTURE.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
namespace traceforge {
struct Point{int64_t ts; double v;};
struct BitWriter{std::vector<uint8_t> b; int used=0;
 void bit(int x){ if(used%8==0)b.push_back(0); if(x)b.back()|=uint8_t(1<<(7-used%8)); used++; }
 void bits(uint64_t x,int n){ for(int i=n-1;i>=0;--i)bit((x>>i)&1); }
};
struct BitReader{const std::vector<uint8_t>&b; int pos=0;
 int bit(){ if(pos>=(int)b.size()*8)throw std::runtime_error("eof"); int x=(b[pos/8]>>(7-pos%8))&1; pos++; return x; }
 uint64_t bits(int n){ uint64_t x=0; for(int i=0;i<n;i++)x=(x<<1)|bit(); return x; }
};
// Gorilla chunk: first ts (64) + first value bits (64), then per point
// delta-of-delta coded in classes, value XOR coded with leading/trailing reuse.
struct Chunk{
 int64_t first_ts=0,last_ts=0; size_t n=0; std::vector<uint8_t> data;
 static Chunk encode(const std::vector<Point>&p){
  Chunk c; if(p.empty())return c; c.first_ts=p.front().ts;c.last_ts=p.back().ts;c.n=p.size();
  BitWriter w; w.bits((uint64_t)p[0].ts,64); uint64_t vb; std::memcpy(&vb,&p[0].v,8); w.bits(vb,64);
  int64_t prev_ts=p[0].ts, prev_delta=0; uint64_t prev_v=vb; int prev_lead=64, prev_trail=0;
  for(size_t i=1;i<p.size();i++){
   int64_t delta=p[i].ts-prev_ts; int64_t dod=delta-prev_delta; prev_ts=p[i].ts; prev_delta=delta;
   if(dod==0)w.bit(0);
   else if(dod>=-63&&dod<=64){w.bits(0b10,2); w.bits((uint64_t)(dod+63),7);}
   else if(dod>=-255&&dod<=256){w.bits(0b110,3); w.bits((uint64_t)(dod+255),9);}
   else if(dod>=-2047&&dod<=2048){w.bits(0b1110,4); w.bits((uint64_t)(dod+2047),12);}
   else {w.bits(0b1111,4); w.bits((uint64_t)(uint32_t)dod,32);}
   uint64_t cur; std::memcpy(&cur,&p[i].v,8); uint64_t x=cur^prev_v; prev_v=cur;
   if(x==0){w.bit(0); continue;}
   w.bit(1); int lead=__builtin_clzll(x); if(lead>31)lead=31; int trail=__builtin_ctzll(x);
   if(lead>=prev_lead && trail>=prev_trail && prev_lead!=64){ w.bit(0); int mb=64-prev_lead-prev_trail; w.bits(x>>prev_trail,mb); }
   else { w.bit(1); int mb=64-lead-trail; w.bits(lead,5); w.bits(mb==64?0:mb,6); w.bits(x>>trail,mb); prev_lead=lead; prev_trail=trail; }
  }
  c.data=std::move(w.b); return c;
 }
 std::vector<Point> decode() const {
  std::vector<Point> out; if(n==0)return out; BitReader r{data};
  int64_t ts=(int64_t)r.bits(64); uint64_t vb=r.bits(64); double v; std::memcpy(&v,&vb,8);
  out.push_back({ts,v}); int64_t prev_delta=0; uint64_t prev_v=vb; int prev_lead=64,prev_trail=0;
  for(size_t i=1;i<n;i++){
   int64_t dod; if(r.bit()==0)dod=0;
   else if(r.bit()==0)dod=(int64_t)r.bits(7)-63;
   else if(r.bit()==0)dod=(int64_t)r.bits(9)-255;
   else if(r.bit()==0)dod=(int64_t)r.bits(12)-2047;
   else dod=(int32_t)r.bits(32);
   int64_t delta=prev_delta+dod; prev_delta=delta; ts+=delta;
   uint64_t cur;
   if(r.bit()==0)cur=prev_v;
   else if(r.bit()==0){int mb=64-prev_lead-prev_trail; cur=prev_v^(r.bits(mb)<<prev_trail);}
   else {int lead=r.bits(5); int mb=r.bits(6); if(mb==0)mb=64; int trail=64-lead-mb; cur=prev_v^(r.bits(mb)<<trail); prev_lead=lead; prev_trail=trail;}
   prev_v=cur; std::memcpy(&v,&cur,8); out.push_back({ts,v});
  } return out;
 }
 double bytes_per_point() const { return n? (double)data.size()/n : 0; }
};
using Labels=std::map<std::string,std::string>;
struct Series{Labels labels; std::vector<Chunk> sealed; std::vector<Point> head;};
struct Agg{size_t count=0; double sum=0,min=1e300,max=-1e300; double avg()const{return count?sum/count:0;}};
class DB{
 public:
  explicit DB(size_t chunk_points=128):chunk_points_(chunk_points){}
  // Append; out-of-order within head is inserted sorted, older than sealed
  // chunk end is rejected (returns false) rather than silently corrupting.
  bool append(const Labels&labels,int64_t ts,double v){
   std::string key=key_of(labels); auto it=ids_.find(key); size_t id;
   if(it==ids_.end()){id=series_.size(); ids_[key]=id; series_.push_back({labels,{},{}});
     for(auto&[k,val]:labels)index_[k+"="+val].insert(id);}
   else id=it->second;
   Series&s=series_[id];
   if(!s.sealed.empty()&&ts<=s.sealed.back().last_ts)return false;
   auto pos=std::lower_bound(s.head.begin(),s.head.end(),ts,[](const Point&p,int64_t t){return p.ts<t;});
   if(pos!=s.head.end()&&pos->ts==ts)pos->v=v; else s.head.insert(pos,{ts,v});
   if(s.head.size()>=chunk_points_){s.sealed.push_back(Chunk::encode(s.head)); s.head.clear();}
   return true;
  }
  std::vector<size_t> select(const Labels&match) const {
   std::optional<std::set<size_t>> acc;
   for(auto&[k,val]:match){auto it=index_.find(k+"="+val); std::set<size_t> cur=it==index_.end()?std::set<size_t>{}:it->second;
     if(!acc)acc=cur; else {std::set<size_t> nxt; std::set_intersection(acc->begin(),acc->end(),cur.begin(),cur.end(),std::inserter(nxt,nxt.begin())); acc=nxt;}}
   if(!acc){std::vector<size_t> all(series_.size()); for(size_t i=0;i<all.size();i++)all[i]=i; return all;}
   return {acc->begin(),acc->end()};
  }
  std::vector<Point> query(size_t id,int64_t lo,int64_t hi) const {
   std::vector<Point> out; const Series&s=series_.at(id);
   for(auto&c:s.sealed){if(c.last_ts<lo||c.first_ts>hi)continue; for(auto&p:c.decode())if(p.ts>=lo&&p.ts<=hi)out.push_back(p);}
   for(auto&p:s.head)if(p.ts>=lo&&p.ts<=hi)out.push_back(p);
   std::sort(out.begin(),out.end(),[](auto&a,auto&b){return a.ts<b.ts;}); return out;
  }
  Agg aggregate(size_t id,int64_t lo,int64_t hi) const {Agg a; for(auto&p:query(id,lo,hi)){a.count++;a.sum+=p.v;a.min=std::min(a.min,p.v);a.max=std::max(a.max,p.v);} if(!a.count){a.min=a.max=0;} return a;}
  // Counter rate/sec with reset handling (decrease = restart from 0).
  double rate(size_t id,int64_t lo,int64_t hi) const {
   auto pts=query(id,lo,hi); if(pts.size()<2)return 0; double inc=0;
   for(size_t i=1;i<pts.size();i++)inc+=pts[i].v>=pts[i-1].v?pts[i].v-pts[i-1].v:pts[i].v;
   double secs=(pts.back().ts-pts.front().ts)/1000.0; return secs>0?inc/secs:0;
  }
  std::vector<std::pair<int64_t,double>> downsample(size_t id,int64_t lo,int64_t hi,int64_t bucket_ms) const {
   std::map<int64_t,std::pair<double,size_t>> b;
   for(auto&p:query(id,lo,hi)){auto&e=b[(p.ts/bucket_ms)*bucket_ms]; e.first+=p.v; e.second++;}
   std::vector<std::pair<int64_t,double>> out; for(auto&[t,e]:b)out.push_back({t,e.first/e.second}); return out;
  }
  size_t expire(int64_t before_ts){size_t dropped=0; for(auto&s:series_){auto it=std::remove_if(s.sealed.begin(),s.sealed.end(),[&](const Chunk&c){return c.last_ts<before_ts;}); dropped+=s.sealed.end()-it; s.sealed.erase(it,s.sealed.end());} return dropped;}
  size_t series_count()const{return series_.size();}
  size_t stored_bytes()const{size_t n=0;for(auto&s:series_)for(auto&c:s.sealed)n+=c.data.size();return n;}
  size_t sealed_points()const{size_t n=0;for(auto&s:series_)for(auto&c:s.sealed)n+=c.n;return n;}
  bool save(const std::string&path) const {std::ofstream o(path,std::ios::binary); if(!o)return false;
    auto put=[&](auto x){o.write((char*)&x,sizeof(x));}; put((uint64_t)series_.size());
    for(auto&s:series_){put((uint64_t)s.labels.size()); for(auto&[k,v]:s.labels){put((uint64_t)k.size());o<<k;put((uint64_t)v.size());o<<v;}
      // seal head virtually for persistence
      std::vector<Chunk> all=s.sealed; if(!s.head.empty())all.push_back(Chunk::encode(s.head));
      put((uint64_t)all.size()); for(auto&c:all){put(c.first_ts);put(c.last_ts);put((uint64_t)c.n);put((uint64_t)c.data.size());o.write((char*)c.data.data(),c.data.size());}}
    return bool(o);}
  bool load(const std::string&path){std::ifstream in(path,std::ios::binary); if(!in)return false;
    auto get=[&](auto&x){in.read((char*)&x,sizeof(x));}; uint64_t ns; get(ns);
    for(uint64_t i=0;i<ns;i++){uint64_t nl;get(nl); Labels lab;
      for(uint64_t j=0;j<nl;j++){uint64_t a,b;get(a);std::string k(a,' ');in.read(k.data(),a);get(b);std::string v(b,' ');in.read(v.data(),b);lab[k]=v;}
      std::string key=key_of(lab); size_t id=series_.size(); ids_[key]=id; series_.push_back({lab,{},{}});
      for(auto&[k,v]:lab)index_[k+"="+v].insert(id);
      uint64_t nc;get(nc); for(uint64_t j=0;j<nc;j++){Chunk c;uint64_t n,sz;get(c.first_ts);get(c.last_ts);get(n);get(sz);c.n=n;c.data.resize(sz);in.read((char*)c.data.data(),sz);series_.back().sealed.push_back(std::move(c));}}
    return bool(in);}
 private:
  static std::string key_of(const Labels&l){std::string k;for(auto&[a,b]:l)k+=a+"="+b+";";return k;}
  size_t chunk_points_; std::vector<Series> series_; std::unordered_map<std::string,size_t> ids_;
  std::unordered_map<std::string,std::set<size_t>> index_;
};
} // namespace traceforge
