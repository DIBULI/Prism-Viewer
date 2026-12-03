#include "ui/lidar_playback_decoder.hpp"
#include <chrono>
#include <iostream>
#include <stdexcept>

using Decoder=prism_viewer::ui::LidarPlaybackDecoder;
using namespace std::chrono_literals;
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
int main() {
  try {
    std::mutex mutex;std::condition_variable changed;
    std::vector<Decoder::Result> results;
    std::vector<uint32_t> reads;
    bool entered=false,release=false,background=true;
    const auto ui_thread=std::this_thread::get_id();
    Decoder decoder([&](Decoder::Result result) {
      std::lock_guard<std::mutex> lock(mutex);results.push_back(std::move(result));changed.notify_all();
    },[&](const Decoder::Batch& batch,std::vector<Decoder::StoredPoint>* points,std::string* error) {
      std::unique_lock<std::mutex> lock(mutex);
      background=background && std::this_thread::get_id()!=ui_thread;
      reads.push_back(batch.batch_id);
      if(batch.batch_id==1 || batch.batch_id==5) {
        entered=true;changed.notify_all();
        if(!changed.wait_for(lock,5s,[&]{return release;})){*error="test gate timed out";return false;}
      }
      if(batch.batch_id==99){*error="short read";return false;}
      points->resize(batch.batch_id==7?120005:3);
      for(size_t i=0;i<points->size();++i)(*points)[i].x_mm=int(batch.batch_id*1000000+i);
      return true;
    });
    auto batch=[](uint32_t id){Decoder::Batch b;b.batch_id=id;return b;};
    auto wait=[&](auto predicate){std::unique_lock<std::mutex> lock(mutex);return changed.wait_for(lock,10s,predicate);};
    decoder.submit(1,0,{batch(0)});
    require(wait([&]{return results.size()==1;}),"initial async result");
    decoder.submit(1,0,{batch(0),batch(1)});
    require(wait([&]{return entered;}),"blocked disk reader entered");
    // All intermediate targets are replaced while I/O is held; no unbounded queue.
    for(int n=0;n<10000;++n)decoder.submit(1,0,{batch(0),batch(1),batch(2)});
    decoder.submit(1,0,{batch(0),batch(1),batch(2),batch(3)});
    {std::lock_guard<std::mutex> lock(mutex);release=true;}changed.notify_all();
    require(wait([&]{return !results.empty()&&results.back().index==3;}),"latest pending target completed");
    {std::lock_guard<std::mutex> lock(mutex);
      require(background,"file reader ran on UI thread");
      require(reads==std::vector<uint32_t>({0,1,2,3}),"forward window reread cached batches");
      require(results.back().points.size()==12,"forward window lost points");
      entered=false;release=false;}
    decoder.submit(2,0,{batch(5)});
    require(wait([&]{return entered;}),"old generation entered");
    decoder.invalidate(3);decoder.submit(3,10,{batch(6)});
    {std::lock_guard<std::mutex> lock(mutex);release=true;}changed.notify_all();
    require(wait([&]{return results.back().generation==3;}),"seek generation completed");
    {std::lock_guard<std::mutex> lock(mutex);
      for(const auto& r:results)require(r.generation!=2,"stale generation delivered");
      require(results.back().index==10&&results.back().points.size()==3,"old cloud retained after seek");}
    decoder.submit(4,0,{batch(7)});
    require(wait([&]{return results.back().generation==4;}),"large batch completed");
    {std::lock_guard<std::mutex> lock(mutex);
      require(results.back().points.size()==Decoder::kMaximumPoints,"point history unbounded");
      require(results.back().points.front().x_mm==7000005,"recent tail not retained");}
    decoder.submit(5,0,{batch(99)});
    require(wait([&]{return results.back().generation==5;}),"error delivered");
    {std::lock_guard<std::mutex> lock(mutex);require(results.back().points.empty()&&results.back().error=="short read","read failure masked by cached cloud");}
    decoder.submit(6,0,{batch(0)});
    require(wait([&]{return results.back().generation==6;}),"reader recovered after failure");
    std::cout<<"PASS background I/O, latest-target coalescing, seek invalidation, bounded tail, read error/recovery\n";
    return 0;
  } catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
