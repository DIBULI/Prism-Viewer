#include "common/raw8_codec.hpp"
#include "dataset/raw8_recorder.hpp"
#include "dataset/raw8_dataset.hpp"
#include "communication/profile_frame_metadata.hpp"
#include "common/ui_text.hpp"
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QStorageInfo>
#include <QUuid>
#include <QJsonDocument>
#include <QJsonObject>
#include <QCryptographicHash>
#include <condition_variable>
#include <algorithm>
#include <deque>
#include <mutex>
#include <numeric>
#include <sstream>
#include <thread>
#include <iomanip>
#include <locale>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace prism_viewer::dataset {
namespace {
void require(bool ok,const char* message){if(!ok)throw std::runtime_error(message);}
void syncFile(QFileDevice& file){
  require(file.flush(),"RAW8 disk flush failed");
#ifdef _WIN32
  require(_commit(file.handle())==0,"RAW8 disk sync failed");
#else
  require(fsync(file.handle())==0,"RAW8 disk sync failed");
#endif
}
void writeAll(QFileDevice& file,const char* p,qint64 size){
  while(size){const auto n=file.write(p,size);require(n>0,"RAW8 disk write failed");p+=n;size-=n;}
}
constexpr const char* imuHeader="sensor_id,format,flags,sample_id,timestamp_us,timestamp_synced,fsync_event,fsync_delay_valid,sample_gap,ax_mg,ay_mg,az_mg,gx_mdps,gy_mdps,gz_mdps,temp_milli_c,host_elapsed_us\n";
constexpr const char* tumHeader="# Source timestamp[s] ax[m/s^2] ay[m/s^2] az[m/s^2] gx[rad/s] gy[rad/s] gz[rad/s]\n";
std::string imuCsv(const prism::ImuSample& s,uint64_t elapsed){
  std::ostringstream o;o.imbue(std::locale::classic());
  o<<unsigned(s.sensor_id)<<','<<unsigned(s.format)<<','<<s.flags<<','<<s.sample_id<<','<<s.timestamp_us
   <<','<<s.timestamp_synced<<','<<s.fsync_event<<','<<s.fsync_delay_valid<<','<<s.sample_gap;
  for(auto v:s.accel_mg)o<<','<<v;
  for(auto v:s.gyro_mdps)o<<','<<v;
  o<<','<<s.temp_milli_c<<','<<elapsed<<'\n';return o.str();
}
std::string imuTum(const prism::ImuSample& s){
  std::ostringstream o;o.imbue(std::locale::classic());
  o<<s.timestamp_us/1000000<<'.'<<std::setw(6)<<std::setfill('0')<<s.timestamp_us%1000000;
  o<<std::fixed<<std::setprecision(9);
  for(auto v:s.accel_mg)o<<' '<<double(v)*0.00980665;
  for(auto v:s.gyro_mdps)o<<' '<<double(v)*(3.14159265358979323846/180000.0);
  o<<'\n';return o.str();
}
void hashText(QCryptographicHash& h,const std::string& s){
  // QByteArrayView overload is Qt6-only; Linux packages retain Qt5.12.
  h.addData(QByteArray(s.data(),int(s.size())));
}
void verifyFileHash(const std::filesystem::path& path,const QByteArray& expected){
  QFile f(common::fromFilesystemPath(path));require(f.open(QIODevice::ReadOnly),"Cannot read back IMU file");
  QCryptographicHash h(QCryptographicHash::Sha256);
  while(!f.atEnd()){
    const auto b=f.read(65536);require(!b.isEmpty()||f.error()==QFileDevice::NoError,"IMU readback failed");h.addData(b);
  }
  require(h.result()==expected,"IMU disk readback does not match received samples");
}
}
struct Raw8Recorder::Impl {
  using Image=prism::capture::ProfileImage;
  struct Item{std::vector<uint8_t> bytes;unsigned camera;uint32_t id;uint64_t stamp,before;uint32_t transfer;uint8_t format;};
  Raw8RecordingOptions options;
  mutable std::mutex mutex;
  std::condition_variable wake;
  std::deque<Item> queue;
  struct ImuItem{unsigned sensor;std::string csv,tum;};
  std::deque<ImuItem> imu_queue;
  QCryptographicHash imu_hash{QCryptographicHash::Sha256};
  std::array<QCryptographicHash,2> tum_hash{{QCryptographicHash(QCryptographicHash::Sha256),QCryptographicHash(QCryptographicHash::Sha256)}};
  std::array<uint64_t,2> imu_stamp{};
  std::array<uint16_t,2> imu_sequence{};
  const std::chrono::steady_clock::time_point started=std::chrono::steady_clock::now();
  Raw8RecordingStatus state;
  std::array<uint64_t,4> pending{},offset{},stamp{};
  std::array<uint32_t,4> first{},last{};
  uint32_t first_transfer=0,last_transfer=0;
  uint64_t transfers=0;
  uint8_t raw_format=0; // Fixed by the first valid RAW frame across all cameras.
  std::array<uint8_t,4> timing{};
  std::thread worker;
  bool mixed()const{return options.device_model=="21312V0";}
  bool rawCamera(unsigned c)const{return !mixed()||c==1||c==2;}
  unsigned sourceStep(unsigned c)const{return mixed()&&rawCamera(c)?3:1;}
  unsigned width(unsigned c)const{return mixed()?(rawCamera(c)?4096:1280):5120;}
  unsigned height(unsigned c)const{return rawCamera(c)?3072:1024;}
  explicit Impl(const std::filesystem::path& parent,Raw8RecordingOptions o):options(std::move(o)){
    require(options.device_model=="415RSV0"||mixed(),"Unsupported profile recording model");
    require(options.device_serial.find_first_of("\r\n=")==std::string::npos&&
            options.device_serial.find('\0')==std::string::npos,"Invalid recording device serial");
    require(!mixed()||!options.device_serial.empty(),"Device serial unavailable for recording");
    // The host records every received frame. Product capture settings and the
    // on-device TF writer's rate limit do not belong in the Viewer recorder.
    require(options.fps>0&&options.fps<=120,"Invalid configured recording rate");
    require(options.queue_frames&&options.queue_bytes&&options.reserve_bytes>=64*1024*1024ull,
            "Invalid RAW8 recording queue or storage reserve");
    require(!(options.required_imu_mask&~3u)&&options.imu_queue_samples,"Invalid IMU recording limits");
    hashText(imu_hash,imuHeader);for(auto& h:tum_hash)hashText(h,tumHeader);
    const auto path=common::fromFilesystemPath(parent);
    require(QDir(path).exists(),"Recording parent directory does not exist");
    checkSpace(path,128*1024*1024);
    const auto id=QStringLiteral("capture-%1-%2").arg(QDateTime::currentDateTimeUtc().toString("yyyyMMdd-HHmmss"),
        QUuid::createUuid().toString(QUuid::Id128).left(12));
    require(QDir(path).mkdir(id),"Cannot create unique RAW8 dataset");
    state.root=common::toFilesystemPath(QDir(path).filePath(id));
    publish(false);
    worker=std::thread([this]{run();});
  }
  ~Impl(){finish({});if(worker.joinable())worker.join();}
  void checkSpace(const QString& path,uint64_t bytes){
    const QStorageInfo disk(path);
    require(disk.isValid()&&disk.isReady()&&disk.bytesAvailable()>=0,"Cannot query recording storage");
    require(uint64_t(disk.bytesAvailable())>options.reserve_bytes&&
            bytes<uint64_t(disk.bytesAvailable())-options.reserve_bytes,"RAW8 storage reserve reached");
  }
  Raw8RecordingStatus status()const{std::lock_guard<std::mutex> lock(mutex);return state;}
  void finish(const std::string& error){
    std::lock_guard<std::mutex> lock(mutex);
    if(state.done)return;
    state.closing=true;if(state.error.empty())state.error=error;wake.notify_all();
  }
  void fail(const std::string& error){
    std::lock_guard<std::mutex> lock(mutex);
    state.closing=true;if(state.error.empty())state.error=error;wake.notify_all();
  }
  void publish(bool complete){
    std::ostringstream text;
    // Serialize the final error check, manifest commit and terminal state.
    // A companion failure can arrive while the full readback is in progress.
    const bool finalizing=complete;
    std::lock_guard<std::mutex> lock(mutex);
    complete=complete&&state.error.empty();
      const auto drops=std::accumulate(state.dropped.begin(),state.dropped.end(),uint64_t(0));
      text<<"format="<<(mixed()?"prism-mixed-dataset-v1":"prism-raw8-dataset-v1")
          <<"\ndevice_model="<<options.device_model<<"\ndevice_serial="<<options.device_serial
          <<'\n';
      const auto codec=raw_format==prism::capture::kRaw8B8G2 ? common::kB8G2Codec : common::kRiceCodec;
      text<<"codec="<<(mixed()?"per-camera-jpeg-and-raw8-rice":codec)<<'\n';
      if(!mixed())text<<"width=5120\nheight=3072\nsource_bits=8\nfps_per_camera="<<options.fps<<'\n';
      text<<"camera_count=4\nframe_stride=1\ncomplete="<<complete<<"\nbytes="<<state.bytes
          <<"\ndrop_accounting=1\nhas_drops="<<bool(drops)<<"\nframes_complete="<<(!drops&&state.error.empty())
          <<"\nqueue_policy=fail_without_eviction\ndropped_frames_total="<<drops
          <<"\ntiming=per-image-discriminator-device-clock\nrecording_host=viewer\n";
      text<<"transfer_accounting=1\ntransfer_received="<<transfers
          <<"\nfirst_transfer="<<first_transfer<<"\nlast_transfer="<<last_transfer<<'\n';
      text<<"allow_absent_cameras="<<!options.require_all_cameras<<'\n';
      text<<"fps_reference=configured-not-measured\ncompanion_streams="<<options.companion_streams<<'\n';
      text<<"imu_required_mask="<<options.required_imu_mask<<"\nimu_timestamp_domain="<<options.imu_timestamp_domain
          <<"\nimu_queue_policy=fail_without_eviction\nimu_queue_peak="<<state.imu_queue_peak
          <<"\nimu_metadata_sha256="<<imu_hash.result().toHex().constData()<<'\n';
      for(unsigned i=0;i<2;i++)text<<"imu"<<i<<"_received="<<state.imu_received[i]<<"\nimu"<<i<<"_samples="<<state.imu_samples[i]
          <<"\nimu"<<i<<"_tum_sha256="<<tum_hash[i].result().toHex().constData()<<'\n';
      std::string error=state.error;for(char& c:error)if(c=='\n'||c=='\r')c=' ';
      text<<"error="<<error<<'\n';
      for(unsigned c=0;c<4;c++){
        const auto key="camera"+std::to_string(c)+"_";
        if(mixed())text<<key<<"width="<<width(c)<<'\n'<<key<<"height="<<height(c)<<'\n'
            <<key<<"source_bits=8\n"<<key<<"profile="<<(rawCamera(c)?2:1)<<'\n'
            <<key<<"fps_per_camera="<<(rawCamera(c)?2:options.fps)<<'\n'
            <<key<<"source_steps="<<sourceStep(c)<<'\n';
        text<<key<<"images="<<state.frames[c]<<'\n'<<key<<"received="<<state.received[c]<<'\n'
            <<key<<"dropped="<<state.dropped[c]<<'\n'<<key<<"dropped_tail="<<pending[c]<<'\n'
            <<key<<"first_received_frame="<<first[c]<<'\n'<<key<<"last_received_frame="<<last[c]<<'\n';
      }
    QSaveFile file(common::fromFilesystemPath(state.root/"dataset.info"));
    require(file.open(QIODevice::WriteOnly),"Cannot publish RAW8 manifest");
    const auto bytes=text.str();writeAll(file,bytes.data(),qint64(bytes.size()));syncFile(file);
    require(file.commit(),"Cannot commit RAW8 manifest");
    if(finalizing){state.complete=complete;state.done=true;state.closing=true;}
  }
  void append(const Image& image) noexcept {
    try{
      std::lock_guard<std::mutex> lock(mutex);
      if(state.closing||state.done)return;
      using namespace prism::capture;
      const auto& b=image.encoded;const auto* p=b.data();
      const auto c=image.camera;
      require(c<4&&image.width==width(c)&&image.height==height(c),"Invalid profile recording geometry");
      uint32_t id=0;uint64_t time=0;uint8_t mode=0;
      if(rawCamera(c)){
        require(common::isRaw8Format(image.format)&&(!mixed()||image.format==kRaw8Rice)&&
                (!raw_format||raw_format==image.format),"Unexpected RAW8 recording codec");
        const auto header=parseRaw8Header(p,b.size(),b.size(),image.format);
        require(header.camera==c&&header.width==width(c)&&header.height==height(c)&&
          header.timestamp_us==image.timestamp_us&&(!mixed()||header.source_frame_step==sourceStep(c))&&
          (!header.payload_crc_checked||rawCrc32(p+header.bytes,b.size()-header.bytes)==header.encoded_crc),
          "Invalid RAW8 recording frame");
        raw_format=image.format;
        id=header.frame_id;time=header.timestamp_us;mode=header.timing_mode;
      }else{
        const auto metadata=profileJpegMetadata(p,b.size(),b.size(),c);
        require(image.format==2&&metadata&&metadata->timestamp_us==image.timestamp_us,
                "Invalid JPEG recording frame");
        id=metadata->source_frame;time=metadata->timestamp_us;mode=metadata->timing_mode;
      }
      // Agent assigns one global delivery ID per independent image. It is NOT
      // the native per-camera source ID, nor the common trigger group ID.
      require(transfers<UINT32_MAX&&(!transfers||image.frame_id==uint32_t(last_transfer+1u)),
              "RAW8 transport sequence gap/replay");
      require((mode==0||mode==3||mode==4)&&validProfileTiming(mode,time),"Invalid profile image timing");
      require(state.received[c]<UINT32_MAX&&(!state.received[c]||
        (id==uint32_t(last[c]+sourceStep(c))&&(!mode||mode!=timing[c]||time>stamp[c]))),"RAW8 source sequence/timestamp gap");
      if(!state.received[c])first[c]=id;
      if(!transfers)first_transfer=image.frame_id;
      ++transfers;last_transfer=image.frame_id;
      ++state.received[c];last[c]=id;stamp[c]=time;timing[c]=mode;
      // Preserve queued and in-flight frames. Overflow is terminal and visible,
      // never a complete recording with an implicit frame-rate reduction.
      if(queue.size()>=options.queue_frames||b.size()>options.queue_bytes||
          state.queued_bytes>options.queue_bytes-b.size()){
        ++state.dropped[c];++pending[c];
        state.closing=true;state.error="RAW8 recording queue full; recording stopped without eviction";
        wake.notify_all();return;
      }
      queue.push_back({b,c,id,time,pending[c],image.frame_id,image.format});pending[c]=0;state.queued_bytes+=b.size();wake.notify_all();
    }catch(const std::exception& e){fail(e.what());}
    catch(...){fail("RAW8 recording allocation failure");}
  }
  void appendImu(const prism::ImuSample& sample) noexcept {
    try{
      std::lock_guard<std::mutex> lock(mutex);
      if(state.closing||state.done||(!options.required_imu_mask&&!options.record_any_imu))return;
      require(sample.sensor_id<2,"Invalid IMU sensor id");
      const auto c=sample.sensor_id;
      require(options.record_any_imu||(options.required_imu_mask&(1u<<c)),"Unexpected IMU appeared during recording");
      require(imu_queue.size()<options.imu_queue_samples,"IMU recording queue full; recording stopped without eviction");
      const auto elapsed=std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now()-started).count();
      ImuItem item{c,imuCsv(sample,uint64_t(elapsed)),imuTum(sample)};
      imu_queue.push_back(item);
      hashText(imu_hash,item.csv);hashText(tum_hash[c],item.tum);
      const bool first_sample=state.imu_received[c]++==0;
      state.imu_queue_peak=std::max(state.imu_queue_peak,uint64_t(imu_queue.size()));
      // Preserve the offending sample as evidence before failing. Neither a
      // PPS re-anchor nor UI smoothing may rewrite a recorded timestamp.
      const bool valid=(options.record_any_imu||sample.timestamp_synced)&&sample.timestamp_us&&!sample.sample_gap&&
          (first_sample||(uint16_t(sample.sample_id-imu_sequence[c])==1&&sample.timestamp_us>imu_stamp[c]));
      imu_sequence[c]=uint16_t(sample.sample_id);imu_stamp[c]=sample.timestamp_us;
      if(!valid){state.closing=true;if(state.error.empty())state.error="IMU sequence/gap/time validation failed; original samples retained";}
      wake.notify_all();
    }catch(const std::exception& e){fail(e.what());}
    catch(...){fail("IMU recording allocation failure");}
  }
  void run()noexcept{
    try{
      std::array<QFile,4> files,indexes;
      QFile imu_file;std::array<QFile,2> tum_files;
      if(options.required_imu_mask||options.record_any_imu){
        imu_file.setFileName(common::fromFilesystemPath(state.root/"imu_metadata.csv"));
        require(imu_file.open(QIODevice::WriteOnly|QIODevice::NewOnly),"Cannot create original IMU metadata");
        writeAll(imu_file,imuHeader,qint64(std::strlen(imuHeader)));
        for(unsigned c=0;c<2;c++)if(options.record_any_imu||(options.required_imu_mask&(1u<<c))){
          tum_files[c].setFileName(common::fromFilesystemPath(state.root/("imu"+std::to_string(c)+".tum")));
          require(tum_files[c].open(QIODevice::WriteOnly|QIODevice::NewOnly),"Cannot create IMU TUM stream");
          writeAll(tum_files[c],tumHeader,qint64(std::strlen(tumHeader)));
        }
      }
      for(unsigned c=0;c<4;c++){
        const auto base=state.root/("camera"+std::to_string(c));
        files[c].setFileName(common::fromFilesystemPath(base)+(rawCamera(c)?".pr8-stream":".mjpg-stream"));
        indexes[c].setFileName(common::fromFilesystemPath(base)+".jsonl");
        require(files[c].open(QIODevice::WriteOnly|QIODevice::NewOnly)&&
                indexes[c].open(QIODevice::WriteOnly|QIODevice::NewOnly),"Cannot create RAW8 streams");
      }
      for(;;){
        Item item;std::vector<ImuItem> imu_batch;
        {std::unique_lock<std::mutex> lock(mutex);wake.wait(lock,[&]{return state.closing||!queue.empty()||!imu_queue.empty();});
          if(queue.empty()&&imu_queue.empty())break;
          while(!imu_queue.empty()&&imu_batch.size()<256){imu_batch.push_back(std::move(imu_queue.front()));imu_queue.pop_front();}
          if(imu_batch.empty()){item=std::move(queue.front());queue.pop_front();state.queued_bytes-=item.bytes.size();}}
        if(options.before_write)options.before_write();
        if(!imu_batch.empty()){
          checkSpace(common::fromFilesystemPath(state.root),65536);
          for(const auto& imu:imu_batch){
            writeAll(imu_file,imu.csv.data(),qint64(imu.csv.size()));
            writeAll(tum_files[imu.sensor],imu.tum.data(),qint64(imu.tum.size()));
            std::lock_guard<std::mutex> lock(mutex);++state.imu_samples[imu.sensor];
          }
          continue;
        }
        checkSpace(common::fromFilesystemPath(state.root),item.bytes.size()+65536);
        require(state.bytes<=options.limit_bytes&&item.bytes.size()<=options.limit_bytes-state.bytes,
                "RAW8 recording size limit reached");
        const auto c=item.camera;const auto* p=item.bytes.data();
        uint32_t raw_crc=0,encoded_crc=0,trigger=0;uint8_t mode=0;
        if(rawCamera(c)){
          const auto header=prism::capture::parseRaw8Header(p,item.bytes.size(),item.bytes.size(),item.format);
          require(!header.payload_crc_checked||prism::capture::rawCrc32(p+header.bytes,item.bytes.size()-header.bytes)==header.encoded_crc,
                  "RAW8 encoded CRC mismatch");
          raw_crc=header.raw_crc;encoded_crc=header.encoded_crc;trigger=header.trigger_sequence;mode=header.timing_mode;
        }else{
          const auto metadata=profileJpegMetadata(p,item.bytes.size(),item.bytes.size(),c);
          require(bool(metadata),"JPEG source metadata changed before persistence");
          // Store the existing envelope value, without a new image CRC pass.
          raw_crc=prism::capture::rawLe32(p+46);trigger=metadata->trigger_sequence;mode=metadata->timing_mode;
        }
        writeAll(files[c],reinterpret_cast<const char*>(p),qint64(item.bytes.size()));
        QJsonObject row{{"frame_id",double(item.id)},{"transfer_id",double(item.transfer)},{"timestamp_us",double(item.stamp)},
          {"offset",double(offset[c])},{"bytes",double(item.bytes.size())},{"timing_mode",int(mode)},
          {"raw_crc32",double(raw_crc)},{"encoded_crc32",double(encoded_crc)},
          {"dropped_before",double(item.before)}};
        if(trigger)row.insert("trigger_sequence",double(trigger));
        if(item.before)row.insert("drop_reason","disk_queue_full");
        auto json=QJsonDocument(row).toJson(QJsonDocument::Compact);json+='\n';
        writeAll(indexes[c],json.constData(),json.size());
        {std::lock_guard<std::mutex> lock(mutex);++state.frames[c];state.bytes+=item.bytes.size();offset[c]+=item.bytes.size();}
      }
      for(unsigned c=0;c<4;c++){syncFile(files[c]);syncFile(indexes[c]);files[c].close();indexes[c].close();}
      if(options.required_imu_mask||options.record_any_imu){
        syncFile(imu_file);imu_file.close();
        verifyFileHash(state.root/"imu_metadata.csv",imu_hash.result());
        for(unsigned c=0;c<2;c++)if(options.record_any_imu||(options.required_imu_mask&(1u<<c))){
          syncFile(tum_files[c]);tum_files[c].close();
          verifyFileHash(state.root/("imu"+std::to_string(c)+".tum"),tum_hash[c].result());
          require((!(options.required_imu_mask&(1u<<c))||state.imu_received[c])&&state.imu_received[c]==state.imu_samples[c],"Required IMU samples missing on disk");
        }
      }
      {std::lock_guard<std::mutex> lock(mutex);for(auto count:state.received)
        if(options.require_all_cameras&&!count&&state.error.empty())state.error="A camera supplied no RAW8 recording frame";}
      publish(false);
      if(status().error.empty()){
        if(options.before_verify)options.before_verify();
        const auto result=verifyUnpublishedRaw8Dataset(state.root);
        require(result.valid,"RAW8 disk readback validation failed");
        publish(true);
      }
    }catch(const std::exception& e){fail(e.what());try{publish(false);}catch(...){} }
    catch(...){fail("RAW8 writer failure");}
    {std::lock_guard<std::mutex> lock(mutex);queue.clear();imu_queue.clear();state.queued_bytes=0;state.done=true;state.closing=true;}
  }
};
Raw8Recorder::Raw8Recorder(const std::filesystem::path& parent,Raw8RecordingOptions options)
  :impl_(std::make_unique<Impl>(parent,std::move(options))){}
Raw8Recorder::~Raw8Recorder()=default;
void Raw8Recorder::append(const prism::capture::ProfileImage& image)noexcept{impl_->append(image);}
void Raw8Recorder::appendImu(const prism::ImuSample& sample)noexcept{impl_->appendImu(sample);}
void Raw8Recorder::finish(const std::string& error){impl_->finish(error);}
Raw8RecordingStatus Raw8Recorder::status()const{return impl_->status();}
}
