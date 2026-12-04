#include "dataset/common_exporter.hpp"
#include "dataset/dataset_playback.hpp"
#include "dataset/gnss_bag_data.hpp"
#include "common/ui_text.hpp"
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <optional>
#include <sstream>
#include <type_traits>

namespace prism_viewer::dataset {
namespace {
namespace fs = std::filesystem;
struct Cancelled {};
void need(bool ok, const std::string& message) { if (!ok) throw std::runtime_error(message); }
bool within(const fs::path& p,const fs::path& root) {
  auto a=p.begin();for(auto b=root.begin();b!=root.end();++a,++b)if(a==p.end()||*a!=*b)return false;return true;
}
std::string quote(const std::string& s) {
  std::string r="\"";for(char c:s){if(c=='"')r+='"';r+=c;}return r+'"';
}
uint64_t integer(const std::string& s) { return gnss_bag::integer(s); }
uint64_t timestamp(const std::string& s) {
  const auto dot=s.find('.');const auto seconds=integer(s.substr(0,dot));
  auto fraction=dot==std::string::npos?std::string():s.substr(dot+1);
  need(std::all_of(fraction.begin(),fraction.end(),[](char c){return c>='0'&&c<='9';}),"Invalid timestamp fraction");
  if(fraction.size()>6){need(fraction.find_first_not_of('0',6)==std::string::npos,"Timestamp exceeds microsecond precision");fraction.resize(6);}
  fraction.resize(6,'0');const auto micros=integer(fraction);
  need(seconds<=(UINT64_MAX-micros)/1000000,"Timestamp overflow");return seconds*1000000+micros;
}
std::vector<std::string> tokens(const std::string& line) {
  std::istringstream in(line);in.imbue(std::locale::classic());std::vector<std::string> r;
  for(std::string s;in>>s;)r.push_back(s);return r;
}
std::string numeric(const std::string& s) {
  bool ok=false;const double n=QString::fromStdString(s).toDouble(&ok);
  need(ok&&std::isfinite(n),"Invalid/non-finite sensor value");return s;
}
std::string ordinal(uint64_t n) {std::ostringstream o;o<<std::setw(8)<<std::setfill('0')<<n;return o.str();}
struct Context {
  fs::path root;
  DatasetValidationProgressCallback progress;
  DatasetValidationCancelCallback cancelled;
  struct Snapshot {uintmax_t size;fs::file_time_type time;};
  std::map<fs::path,Snapshot> inputs;
  uint64_t zero_timestamps=0,nonincreasing_timestamps=0;
  void check()const {if(cancelled&&cancelled())throw Cancelled{};}
  bool exists(const fs::path& p) {
    const auto s=fs::symlink_status(p);
    if(!fs::exists(s))return false;
    need(fs::is_regular_file(s)&&!fs::is_symlink(s)&&within(fs::canonical(p),root),
         "Missing, linked or non-local source file: "+p.filename().u8string());
    if(!inputs.count(p))inputs.emplace(p,Snapshot{fs::file_size(p),fs::last_write_time(p)});
    return true;
  }
  void local(const fs::path& p) {need(exists(p),"Missing source file: "+p.filename().u8string());}
  void stable() {
    for(const auto& p:inputs){check();local(p.first);
      need(fs::file_size(p.first)==p.second.size&&fs::last_write_time(p.first)==p.second.time,
           "Source changed during export: "+p.first.filename().u8string());}
  }
  void notify(uint64_t n,const std::string& s) {check();if(progress)progress(n,s);}
  void stamp(uint64_t stamp,std::optional<uint64_t>& previous) {
    if(!stamp)++zero_timestamps;if(previous&&stamp<=*previous)++nonincreasing_timestamps;previous=stamp;
  }
};
void openOutput(QFile& f,const fs::path& p) {
  fs::create_directories(p.parent_path());f.setFileName(common::fromFilesystemPath(p));
  need(f.open(QIODevice::WriteOnly|QIODevice::NewOnly),"Cannot create output: "+p.filename().u8string());
}
void write(QFile& f,const QByteArray& data) {need(f.write(data)==data.size(),"Export write failed (disk full?)");}
void line(QFile& f,const std::string& data) {write(f,QByteArray::fromStdString(data+"\n"));}
void finish(QFile& f) {need(f.flush(),"Export flush failed");f.close();}
void copy(Context& ctx,const fs::path& from,const fs::path& to) {
  ctx.local(from);QFile in(common::fromFilesystemPath(from)),out;need(in.open(QIODevice::ReadOnly),"Cannot open source");openOutput(out,to);
  while(!in.atEnd()){ctx.check();const auto bytes=in.read(1024*1024);need(in.error()==QFile::NoError,"Source read failed");write(out,bytes);}
  finish(out);
}
template<class Consumer> void rows(Context& ctx,const fs::path& file,Consumer consume) {
  if(!ctx.exists(file))return;
  QFile input(common::fromFilesystemPath(file));need(input.open(QIODevice::ReadOnly),"Cannot open index");
  uint64_t n=0;
  while(!input.atEnd()) {
    ctx.check();auto b=input.readLine(65538);++n;
    need(b.size()<=65536,"Oversized index row: "+file.filename().u8string());
    b=b.trimmed();if(b.isEmpty()||b.startsWith('#'))continue;
    try {consume(b.toStdString(),n);}catch(const Cancelled&){throw;}
    catch(const std::exception& e){throw std::runtime_error(file.filename().u8string()+":"+std::to_string(n)+": "+e.what());}
  }
  need(input.error()==QFile::NoError,"Source index read failed");
}
QJsonObject metadata(Context& ctx) {
  const auto file=ctx.root/"dataset.info";QJsonObject meta;
  if(!ctx.exists(file))return meta;
  need(fs::file_size(file)<=1024*1024,"Oversized dataset.info");
  QFile f(common::fromFilesystemPath(file));need(f.open(QIODevice::ReadOnly),"Cannot open dataset.info");auto bytes=f.readAll();
  if(bytes.startsWith("\xef\xbb\xbf"))bytes.remove(0,3);
  if(bytes.trimmed().startsWith('{')) {
    QJsonParseError error;auto doc=QJsonDocument::fromJson(bytes,&error);
    need(error.error==QJsonParseError::NoError&&doc.isObject(),"Invalid dataset.info");meta=doc.object();
    if(meta.contains("complete"))need(meta["complete"].toBool(false)||meta["complete"].toInt(-1)==1,"Recording is not complete");
  } else {
    for(const auto& raw:bytes.split('\n')) {
      const auto b=raw.trimmed();if(b.isEmpty()||b.startsWith('#'))continue;
      const int at=b.indexOf('=');need(at>0,"Invalid dataset.info");
      auto key=QString::fromUtf8(b.left(at)).trimmed();need(!meta.contains(key),"Duplicate metadata key");
      meta.insert(key,QString::fromUtf8(b.mid(at+1)).trimmed());
    }
    if(meta.contains("complete"))need(meta["complete"].toString()=="1","Recording is not complete");
  }
  return meta;
}
uint64_t imu(Context& ctx,const fs::path& file,const fs::path& dest,bool lidar) {
  if(!ctx.exists(file))return 0;
  QFile out;openOutput(out,dest);
  line(out,"timestamp_us,accel_x_m_s2,accel_y_m_s2,accel_z_m_s2,gyro_x_rad_s,gyro_y_rad_s,gyro_z_rad_s"+
      std::string(lidar?",model,device_type,time_type,sample_id,timestamp_raw_ns,timestamp_synced,tai_offset_applied":""));
  uint64_t count=0;std::optional<uint64_t> previous;
  rows(ctx,file,[&](const std::string& text,uint64_t) {
    auto t=tokens(text);need(t.size()==7||(lidar&&(t.size()==13||t.size()==14)),"Invalid IMU column count");
    const auto stamp=timestamp(t[0]);ctx.stamp(stamp,previous);
    std::string row=std::to_string(stamp);for(size_t i=1;i<7;++i)row+=","+numeric(t[i]);
    if(lidar) {
      if(t.size()>7){
        for(size_t i=7;i<t.size();++i)(void)integer(t[i]);
        need((integer(t[7])==1||integer(t[7])==2||integer(t[7])==4)&&integer(t[8])<=255&&integer(t[9])<=255&&integer(t[10])<=UINT32_MAX&&integer(t[12])<=1,"Invalid LiDAR IMU metadata");
        if(t.size()==14)need(integer(t[13])<=1&&(!integer(t[13])||integer(t[12])),"Invalid TAI flag");
      }
      for(size_t i=7;i<14;++i)row+=","+(i<t.size()?t[i]:"");
    }
    line(out,row);++count;if(count%512==0)ctx.notify(count,file.filename().u8string());
  });
  finish(out);ctx.notify(count,file.filename().u8string());return count;
}
DatasetPlaybackLidarBatch batch(Context& ctx,const std::string& text,bool& timing) {
  auto t=tokens(text);need(t.size()==10||t.size()==13,"Invalid LiDAR index column count");timing=t.size()==13;
  DatasetPlaybackLidarBatch b;b.timestamp_us=timestamp(t[0]);
  auto rel=fs::u8path(t[1]);need(!rel.is_absolute()&&!rel.has_root_name(),"Absolute LiDAR source path");
  for(const auto& part:rel)need(part!="..","LiDAR source path escapes dataset");
  b.container_path=ctx.root/rel;ctx.local(b.container_path);
  b.byte_offset=integer(t[2]);const auto bytes=integer(t[3]),points=integer(t[4]),model=integer(t[5]);
  need(model>=1&&model<=4&&points>0&&points<=1000000&&bytes==points*(model==3?24:16),"Invalid LiDAR batch size/model");
  need(integer(t[6])<=255&&integer(t[7])<=255&&integer(t[8])<=UINT32_MAX,"Invalid LiDAR source metadata");
  b.byte_size=uint32_t(bytes);b.point_count=uint32_t(points);b.model=uint8_t(model);b.device_type=uint8_t(integer(t[6]));
  b.time_type=uint8_t(integer(t[7]));b.batch_id=uint32_t(integer(t[8]));b.timestamp_raw=integer(t[9]);
  const auto size=ctx.inputs.at(b.container_path).size;
  need(b.byte_offset<=size&&bytes<=size-b.byte_offset,"Truncated LiDAR container");
  if(timing) {
    need(integer(t[10])<=UINT16_MAX&&integer(t[11])<=1&&integer(t[12])<=1&&(!integer(t[12])||integer(t[11])),"Invalid LiDAR timing");
    b.time_interval_100ns=uint16_t(integer(t[10]));b.timestamp_synced=integer(t[11])!=0;b.tai_offset_applied=integer(t[12])!=0;
    need(model!=3||!b.time_interval_100ns,"XT32 requires explicit point timing");
  }
  return b;
}
template<class T> void little(QByteArray& out,T value) {
  static_assert(std::is_integral<T>::value,"integer only");using U=typename std::make_unsigned<T>::type;U bits=U(value);
  for(size_t n=0;n<sizeof(T);++n)out.append(char((bits>>(8*n))&255));
}
void f32(QByteArray& out,float value){uint32_t bits;std::memcpy(&bits,&value,4);little(out,bits);}
void f64(QByteArray& out,double value){uint64_t bits;std::memcpy(&bits,&value,8);little(out,bits);}
void lidar(Context& ctx,const fs::path& dir,CommonExportResult& result) {
  if(!ctx.exists(ctx.root/"lidar.tum"))return;
  QFile frames,batches;openOutput(frames,dir/"frames.csv");openOutput(batches,dir/"batches.csv");
  line(frames,"file,timestamp_us,point_count,model,time_type,timestamp_synced,tai_offset_applied");
  line(batches,"file,point_start,point_count,timestamp_us,batch_id,model,device_type,time_type,timestamp_raw,time_interval_100ns,timestamp_synced,tai_offset_applied,source_container,source_offset,source_bytes");
  QByteArray payload;uint64_t count=0,base=0;DatasetPlaybackLidarBatch first;bool first_timing=false;std::optional<uint64_t> previous;
  std::string name;
  auto flush=[&] {
    if(!count)return;
    QFile out;openOutput(out,dir/name);
    const std::string header="# .PCD v0.7 - Point Cloud Data file format\nVERSION 0.7\n"
      "FIELDS x y z intensity x_mm y_mm z_mm offset_ns offset_valid tag ring return_id confidence line line_valid batch_id\n"
      "SIZE 4 4 4 4 4 4 4 8 1 1 2 1 1 1 1 4\n"
      "TYPE F F F F I I I F U U U U U U U U\n"
      "COUNT 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1 1\n"
      "WIDTH "+std::to_string(count)+"\nHEIGHT 1\nVIEWPOINT 0 0 0 1 0 0 0\nPOINTS "+std::to_string(count)+"\nDATA binary\n";
    write(out,QByteArray::fromStdString(header));write(out,payload);finish(out);
    line(frames,quote(name)+","+std::to_string(base)+","+std::to_string(count)+","+std::to_string(first.model)+","+std::to_string(first.time_type)+","+
         (first_timing?(first.timestamp_synced?"1":"0"):"")+","+(first_timing?(first.tai_offset_applied?"1":"0"):""));
    ++result.lidar_files;payload.clear();count=0;
  };
  rows(ctx,ctx.root/"lidar.tum",[&](const std::string& text,uint64_t) {
    bool timing=false;auto b=batch(ctx,text,timing);ctx.stamp(b.timestamp_us,previous);
    if(count&&(b.timestamp_us<base||b.timestamp_us-base>=100000||count+b.point_count>1000000||b.model!=first.model||
       b.device_type!=first.device_type||b.time_type!=first.time_type||timing!=first_timing||b.timestamp_synced!=first.timestamp_synced||b.tai_offset_applied!=first.tai_offset_applied))flush();
    if(!count){base=b.timestamp_us;first=b;first_timing=timing;name=ordinal(result.lidar_files)+"_"+std::to_string(base)+".pcd";}
    std::vector<DatasetPlaybackLidarPoint> points;std::string error;need(loadDatasetLidarPoints(b,&points,&error),error);
    need(points.size()==b.point_count,"LiDAR point count mismatch");
    line(batches,quote(name)+","+std::to_string(count)+","+std::to_string(points.size())+","+std::to_string(b.timestamp_us)+","+
      std::to_string(b.batch_id)+","+std::to_string(b.model)+","+std::to_string(b.device_type)+","+std::to_string(b.time_type)+","+std::to_string(b.timestamp_raw)+","+
      (timing?std::to_string(b.time_interval_100ns):"")+","+(timing?(b.timestamp_synced?"1":"0"):"")+","+(timing?(b.tai_offset_applied?"1":"0"):"")+","+
      quote(fs::relative(b.container_path,ctx.root).generic_u8string())+","+std::to_string(b.byte_offset)+","+std::to_string(b.byte_size));
    for(size_t i=0;i<points.size();++i) {
      if(i%4096==0)ctx.check();const auto& p=points[i];
      f32(payload,float(p.x_mm)/1000.f);f32(payload,float(p.y_mm)/1000.f);f32(payload,float(p.z_mm)/1000.f);f32(payload,float(p.reflectivity));
      little(payload,p.x_mm);little(payload,p.y_mm);little(payload,p.z_mm);
      const bool valid=b.model==3||(timing&&b.time_interval_100ns>0);
      const int64_t offset=b.model==3?p.offset_ns:points.size()>1?int64_t((uint64_t(i)*b.time_interval_100ns*100+(points.size()-1)/2)/(points.size()-1)):0;
      f64(payload,valid?double((b.timestamp_us-base)*1000)+double(offset):0.0);
      little(payload,uint8_t(valid));little(payload,p.tag);little(payload,p.ring);little(payload,p.return_id);little(payload,p.confidence);
      little(payload,p.line);little(payload,uint8_t(p.line_valid));little(payload,b.batch_id);
    }
    count+=points.size();result.lidar_points+=points.size();++result.lidar_batches;ctx.notify(result.lidar_points,"LiDAR");
  });
  flush();finish(frames);finish(batches);
}
void gnss(Context& ctx,const fs::path& dir,CommonExportResult& result,QJsonArray& files) {
  // These receiver CSV files already carry explicit columns, units and epochs.
  for(const auto* name:{"gnss_receiver.csv","gnss_receiver_rtk.csv","gnss_quality.csv","gnss_status.csv","gnss_raw_status.csv","gps_rtk.csv"}) {
    const auto p=ctx.root/name;if(!ctx.exists(p))continue;copy(ctx,p,dir/name);files.append(name);
  }
  for(const auto* name:{"gnss_raw.bin","gnss_raw.csv","cors_rtcm.bin","cors_rtcm.csv","rover_rtcm.bin","rover_rtcm.csv","base_rtcm.bin","base_rtcm.csv"}) {
    const auto p=ctx.root/name;if(!ctx.exists(p))continue;copy(ctx,p,dir/"raw"/name);files.append(QString("raw/")+name);
  }
  const auto index=ctx.root/"gnss_observations.csv";
  if(!ctx.exists(index))return;
  QFile binary(common::fromFilesystemPath(ctx.root/"gnss_observations.bin")),out;
  if(ctx.exists(ctx.root/"gnss_observations.bin"))need(binary.open(QIODevice::ReadOnly),"Cannot open GNSS observation payload");
  openOutput(out,dir/"sentences.csv");
  line(out,"recording_elapsed_us,agent_session,sequence,agent_received_monotonic_ms,checksum_valid,sentence");
  std::vector<std::string> columns;
  rows(ctx,index,[&](const std::string& text,uint64_t) {
    auto cells=gnss_bag::splitCsv(text);if(columns.empty()){columns=cells;auto sorted=cells;std::sort(sorted.begin(),sorted.end());need(std::adjacent_find(sorted.begin(),sorted.end())==sorted.end(),"Duplicate GNSS CSV column");return;}
    need(cells.size()==columns.size(),"Invalid GNSS CSV column count");
    gnss_bag::Row row;for(size_t i=0;i<cells.size();++i)row.emplace(columns[i],cells[i]);
    auto field=[&](const char* name)->const std::string&{return gnss_bag::field(row,name);};
    const auto offset=integer(field("byte_offset")),bytes=integer(field("byte_size"));
    need(binary.isOpen()&&bytes>0&&bytes<=65536&&offset<=uint64_t(binary.size())&&bytes<=uint64_t(binary.size())-offset,"Invalid GNSS byte range");
    need(integer(field("checksum_valid"))<=1,"Invalid GNSS checksum flag");
    std::string data;for(const auto* k:{"recording_elapsed_us","agent_session","sequence","agent_received_monotonic_ms","checksum_valid"}){(void)integer(field(k));data+=field(k)+",";}
    need(binary.seek(qint64(offset)),"Cannot seek GNSS payload");auto sentence=binary.read(qint64(bytes));need(uint64_t(sentence.size())==bytes,"Truncated GNSS payload");
    line(out,data+quote(sentence.toStdString()));++result.gnss_observations;if(result.gnss_observations%256==0)ctx.notify(result.gnss_observations,"RTK/GNSS");
  });
  finish(out);files.append("sentences.csv");
}
}
CommonExportResult exportCommonDataset(const fs::path& source,const fs::path& destination,
    const DatasetValidationProgressCallback& progress,const DatasetValidationCancelCallback& cancelled) {
  CommonExportResult result;
  try {
    Context ctx{fs::canonical(source),progress,cancelled};ctx.check();
    need(!destination.empty()&&!fs::exists(fs::symlink_status(destination)),"Choose a new output directory; existing files will not be replaced");
    need(fs::is_directory(destination.parent_path())&&!within(fs::weakly_canonical(destination),ctx.root),"Output must be outside source with an existing parent directory");
    auto meta=metadata(ctx);const auto identity=readDatasetIdentity(ctx.root);
    need(identity.model=="413GSV0"||identity.model=="415RSV0"||identity.model=="21312V0","Unsupported dataset model");
    QTemporaryDir stage(common::fromFilesystemPath(destination.parent_path()/".prism-data-export-XXXXXX"));need(stage.isValid(),"Cannot create export staging directory");
    const auto dir=common::toFilesystemPath(stage.path());bool cameras=false;
    for(unsigned c=0;c<4;++c) {
      const auto index=ctx.root/(identity.raw8_recording||identity.mixed_recording?"camera"+std::to_string(c)+".jsonl":"cam"+std::to_string(c)+".tum");
      const bool present=ctx.exists(index);
      cameras=cameras||(present&&fs::file_size(index)>0);
    }
    if(cameras) {
      // Existing image reader preserves independent camera ordering and native pixels.
      auto images=exportImageSequence(ctx.root,dir/"cameras",progress,cancelled);
      if(images.cancelled)throw Cancelled{};need(images.success,images.error);result.images=images.images;
    }
    for(unsigned s=0;s<2;++s)result.imu_samples[s]=imu(ctx,ctx.root/("imu"+std::to_string(s)+".tum"),dir/"imu"/("imu"+std::to_string(s)+".csv"),false);
    lidar(ctx,dir/"lidar",result);
    result.lidar_imu_samples=imu(ctx,ctx.root/"lidar_imu.tum",dir/"lidar"/"imu.csv",true);
    QJsonArray gnss_files;gnss(ctx,dir/"gnss",result,gnss_files);
    need(cameras||result.images[0]||result.imu_samples[0]||result.imu_samples[1]||result.lidar_batches||result.lidar_imu_samples||!gnss_files.isEmpty(),"Dataset contains no exportable sensor data");
    for(const auto* name:{"dataset.info","time_sync.csv","imu_metadata.csv","imu_arrival.csv","imu_batches.csv"})
      if(ctx.exists(ctx.root/name))copy(ctx,ctx.root/name,dir/"metadata"/name);
    ctx.stable();ctx.check();
    QJsonArray camera_counts,imu_counts;for(auto n:result.images)camera_counts.append(double(n));for(auto n:result.imu_samples)imu_counts.append(double(n));
    QJsonObject streams;
    for(unsigned c=0;c<4;++c)streams.insert(QStringLiteral("camera%1").arg(c),result.images[c]?"exported":"no recorded frames");
    for(unsigned s=0;s<2;++s)streams.insert(QStringLiteral("imu%1").arg(s),result.imu_samples[s]?"exported":"no recorded samples");
    streams.insert("lidar",result.lidar_points?"exported":"no recorded points");
    streams.insert("lidar_imu",result.lidar_imu_samples?"exported":"no recorded samples");
    streams.insert("gnss",gnss_files.isEmpty()?"no recorded files":"exported; see gnss_files and source status");
    QJsonObject receipt{{"format","prism-common-export-v1"},{"complete",true},{"device_model",QString::fromStdString(identity.model)},
      {"device_serial",meta.value("device_serial").toString()},{"streams",streams},{"source_metadata",meta},{"camera_images",camera_counts},{"imu_samples",imu_counts},
      {"lidar_points",double(result.lidar_points)},{"lidar_files",double(result.lidar_files)},{"lidar_batches",double(result.lidar_batches)},
      {"lidar_imu_samples",double(result.lidar_imu_samples)},{"gnss_observations",double(result.gnss_observations)},{"gnss_files",gnss_files},
      {"zero_sensor_timestamps",double(ctx.zero_timestamps)},{"nonincreasing_sensor_timestamps",double(ctx.nonincreasing_timestamps)},
      {"timestamp_policy","Original per-stream values and order; no resampling, UTC inference, alignment or clock conversion. GNSS recording_elapsed_us and receiver epochs are distinct clocks."},
      {"lidar_policy","100ms display-independent windows; at most 1000000 points per file. No coordinate transform, filtering, deduplication or sorting. frames.csv and batches.csv retain source timing and ranges."}};
    QFile info;openOutput(info,dir/"export.json");write(info,QJsonDocument(receipt).toJson());finish(info);
    QFile readme;openOutput(readme,dir/"README.txt");
    write(readme,QByteArray("Prism common dataset export\n\n"
      "cameras/cameraN: original JPEG or lossless native Bayer8 grayscale PNG; frames.csv metadata.\n"
      "imu/imuN.csv and lidar/imu.csv: timestamp_us, acceleration m/s^2, angular velocity rad/s.\n"
      "lidar/*.pcd: PCD0.7 little-endian binary, XYZ metres, intensity 0..255; exact x_mm/y_mm/z_mm retained.\n"
      "offset_ns (float64 integer) is relative to frames.csv timestamp_us; only usable when offset_valid=1.\n"
      "Livox offsets derive from recorded packet interval; XT32 preserves explicit offsets. Missing point times remain invalid.\n"
      "ring/return/confidence apply to XT32; line/line_valid apply to Livox. No extrinsic rotation is applied.\n"
      "lidar/frames.csv + batches.csv map every source batch into a 100ms window, retaining order and timestamps.\n"
      "gnss: original receiver position/quality CSV, lossless sentences.csv and available raw correction files.\n"
      "GNSS receiver epoch, recording elapsed time and device sensor time are different clocks; do not assume UTC alignment.\n"
      "metadata: source manifest and available time-sync/arrival metadata. export.json records counts and source metadata.\n"
      "Absent streams have zero counts / no data files; unknown source fields stay empty, explicit zero values stay zero.\n"
      "Original source dataset is unchanged. Cancellation/failure never publishes partial output.\n"));finish(readme);
    ctx.check();need(!fs::exists(fs::symlink_status(destination)),"Output appeared during export");
    need(QDir().rename(stage.path(),common::fromFilesystemPath(destination)),"Cannot finalize export directory");stage.setAutoRemove(false);result.success=true;
  }catch(const Cancelled&){result.cancelled=true;result.error="Export cancelled";}
   catch(const std::exception& e){result.error=e.what();}
  return result;
}
}
