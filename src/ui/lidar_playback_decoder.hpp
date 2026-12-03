#pragma once

#include "dataset/dataset_playback.hpp"
#include "prism/usb/telemetry.hpp"
#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>

namespace prism_viewer::ui {
// A display-only recent window, not a recorder/export reader. One worker and
// one pending target keep scrubbing bounded even on slow storage.
class LidarPlaybackDecoder {
 public:
  static constexpr size_t kMaximumPoints = 120000;
  static constexpr size_t kMaximumBatches = 512;
  using Batch = dataset::DatasetPlaybackLidarBatch;
  using StoredPoint = dataset::DatasetPlaybackLidarPoint;
  using Loader = std::function<bool(const Batch&, std::vector<StoredPoint>*, std::string*)>;
  struct Result {
    uint64_t generation = 0;
    size_t index = 0;
    std::vector<prism::LidarPoint> points;
    std::string error;
  };
  explicit LidarPlaybackDecoder(std::function<void(Result)> deliver,
                               Loader loader = dataset::loadDatasetLidarPoints)
      : deliver_(std::move(deliver)), loader_(std::move(loader)), thread_([this]{run();}) {}
  ~LidarPlaybackDecoder() {
    {std::lock_guard<std::mutex> lock(mutex_);stop_=true;pending_.reset();}
    wake_.notify_one();thread_.join();
  }
  void invalidate(uint64_t generation) {
    std::lock_guard<std::mutex> lock(mutex_);
    generation_=generation;pending_.reset();
  }
  void submit(uint64_t generation, size_t first, std::vector<Batch> batches) {
    if(batches.empty() || batches.size()>kMaximumBatches) return;
    {std::lock_guard<std::mutex> lock(mutex_);
      generation_=generation;pending_=Request{generation,first,std::move(batches)};}
    wake_.notify_one();
  }
 private:
  struct Request {uint64_t generation;size_t first;std::vector<Batch> batches;};
  std::function<void(Result)> deliver_;
  Loader loader_;
  std::mutex mutex_;
  std::condition_variable wake_;
  bool stop_=false;
  uint64_t generation_=0;
  std::optional<Request> pending_;
  std::thread thread_;
  bool current(uint64_t generation) {
    std::lock_guard<std::mutex> lock(mutex_);
    return !stop_ && generation==generation_;
  }
  void run() {
    std::deque<prism::LidarPoint> history;
    std::optional<size_t> last;
    uint64_t cache_generation=0;
    for(;;) {
      Request request;
      {std::unique_lock<std::mutex> lock(mutex_);
        wake_.wait(lock,[this]{return stop_ || pending_.has_value();});
        if(stop_)return;request=std::move(*pending_);pending_.reset();}
      Result result;result.generation=request.generation;
      result.index=request.first+request.batches.size()-1;
      if(cache_generation!=request.generation || !last || result.index<*last || request.first>*last+1) {
        history.clear();last.reset();cache_generation=request.generation;
      }
      for(size_t n=0;n<request.batches.size();++n) {
        if(!current(request.generation)) break;
        const size_t index=request.first+n;
        if(last && index<=*last)continue;
        std::vector<StoredPoint> stored;
        try {
          if(!loader_(request.batches[n],&stored,&result.error)) {
            if(result.error.empty())result.error="LiDAR read failed";
            break;
          }
        } catch(const std::exception& e) {result.error=e.what();break;}
        const size_t first=stored.size()>kMaximumPoints?stored.size()-kMaximumPoints:0;
        const size_t incoming=stored.size()-first;
        while(history.size()+incoming>kMaximumPoints)history.pop_front();
        for(size_t p=first;p<stored.size();++p) {const auto& s=stored[p];
          history.push_back({s.x_mm,s.y_mm,s.z_mm,s.reflectivity,s.tag,s.ring,
                            s.offset_ns,s.return_id,s.confidence,s.line,s.line_valid});}
        last=index;
      }
      if(!current(request.generation))continue;
      if(result.error.empty())result.points.assign(history.begin(),history.end());
      else {history.clear();last.reset();}
      deliver_(std::move(result));
    }
  }
};
} // namespace prism_viewer::ui
