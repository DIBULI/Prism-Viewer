#include "ui/camera_exposure_panel.hpp"
#include "ui/mixed_exposure_panel.hpp"
#include "common/ui_text.hpp"

#include <QtWidgets/QApplication>
#include <QtWidgets/QComboBox>
#include <QtWidgets/QDoubleSpinBox>
#include <QtWidgets/QFrame>
#include <QtWidgets/QLabel>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QSizePolicy>
#include <QtWidgets/QSpinBox>

#include <cmath>
#include <cstdlib>
#include <iostream>

namespace {

void require(bool condition, const char* message) {
  if (!condition) {
    std::cerr << "FAIL: " << message << '\n';
    std::exit(1);
  }
}

bool near(double actual, double expected) {
  return std::abs(actual - expected) < 1e-9;
}

}  // namespace

int main(int argc, char** argv) {
  QApplication app(argc, argv);
  {
    prism_viewer::ui::MixedExposurePanel mixed;mixed.setAvailability(true);
    mixed.setStyleSheet(QStringLiteral(
        "QWidget {font-size:10pt;}"
        "QGroupBox {border:1px solid #dfe6ef; margin-top:14px; padding:11px; font-weight:600;}"
        "QPushButton {border:1px solid #c9d4e2; padding:7px 13px;}"
        "QComboBox,QAbstractSpinBox {border:1px solid #c9d4e2; padding:6px 9px;}"));
    prism::ExposureGroupConfiguration global,raw;global.effective_max_exposure_us=78333;
    raw.group=1;raw.automatic_camera_mask=6;raw.min_exposure_us=54;raw.max_exposure_us=raw.effective_max_exposure_us=18432;
    raw.max_gain_x1024=28672;raw.manual_exposure_us={9216,4608};
    mixed.setConfiguration(global,false);mixed.setConfiguration(raw,false);
    mixed.resize(360,900);mixed.show();QApplication::processEvents();
    require(mixed.minimumSizeHint().width()<=360,
            "independent exposure groups fit the compact sidebar");
    auto* g=mixed.findChild<QGroupBox*>(QStringLiteral("exposureBank0"));
    auto* r=mixed.findChild<QGroupBox*>(QStringLiteral("exposureBank1"));
    require(g&&r,"missing independent exposure banks");
    auto* target=r->findChild<QSpinBox*>(QStringLiteral("target"));target->setValue(77);
    global.target_brightness=30;mixed.setConfiguration(global,true);
    require(target->value()==77,"global refresh discarded unsubmitted RAW target");
    require(r->findChild<QDoubleSpinBox*>(QStringLiteral("maxGain"))->maximum()==28,"RAW gain ceiling changed");
    require(g->findChild<QDoubleSpinBox*>(QStringLiteral("maxGain"))->maximum()==124,"global gain ceiling was restricted by RAW bank");
    unsigned requests=0;mixed.on_request=[&](uint8_t group,std::optional<prism::ExposureGroupConfiguration> c){
      ++requests;require(group==1&&c&&c->target_brightness==77&&c->automatic_camera_mask==6,"RAW apply addressed wrong bank");};
    auto buttons=r->findChildren<QPushButton*>();require(buttons.size()==2,"missing per-bank actions");buttons[1]->click();
    require(requests==1,"RAW group apply did not run");
  }
  prism_viewer::ui::CameraExposurePanel panel;

  auto* gain0 = panel.findChild<QDoubleSpinBox*>(
      QStringLiteral("camera0GainSpin"));
  auto* exposure0 = panel.findChild<QSpinBox*>(
      QStringLiteral("camera0ExposureSpin"));
  auto* mode0 = panel.findChild<QComboBox*>(
      QStringLiteral("camera0ExposureModeCombo"));
  auto* min_exposure = panel.findChild<QSpinBox*>(
      QStringLiteral("cameraMinExposureSpin"));
  auto* max_exposure = panel.findChild<QSpinBox*>(
      QStringLiteral("cameraMaxExposureSpin"));
  auto* min_gain = panel.findChild<QDoubleSpinBox*>(
      QStringLiteral("cameraMinGainSpin"));
  auto* max_gain = panel.findChild<QDoubleSpinBox*>(
      QStringLiteral("cameraMaxGainSpin"));
  auto* message = panel.findChild<QLabel*>(
      QStringLiteral("cameraExposureMessage"));
  auto* target_label = panel.findChild<QLabel*>(
      QStringLiteral("cameraTargetBrightnessLabel"));
  auto* effective_max_label = panel.findChild<QLabel*>(
      QStringLiteral("cameraEffectiveMaxExposureLabel"));
  auto* camera0_card = panel.findChild<QFrame*>(
      QStringLiteral("camera0ExposureCard"));
  auto* camera1_card = panel.findChild<QFrame*>(
      QStringLiteral("camera1ExposureCard"));
  require(gain0 != nullptr && exposure0 != nullptr,
          "camera 0 exposure and gain controls are discoverable");
  require(mode0 != nullptr && min_exposure != nullptr &&
              max_exposure != nullptr && min_gain != nullptr &&
              max_gain != nullptr && message != nullptr,
          "automatic exposure limit controls are discoverable");
  require(target_label != nullptr && effective_max_label != nullptr &&
              camera0_card != nullptr && camera1_card != nullptr,
          "compact exposure layout elements are discoverable");
  require(message->sizePolicy().verticalPolicy() == QSizePolicy::Maximum,
          "exposure status remains content-height instead of stretching");
  panel.resize(360, 900);
  panel.show();
  QApplication::processEvents();
  require(panel.minimumSizeHint().width() <= 360,
          "exposure panel fits the narrow camera tools sidebar");
  require(target_label->wordWrap() && effective_max_label->wordWrap(),
          "long automatic-limit text wraps instead of clipping");
  require(exposure0->width() >= 105 && gain0->width() >= 105 &&
              exposure0->geometry().right() < gain0->geometry().left(),
          "per-camera numeric controls remain readable and non-overlapping");
  require(mode0->width() >= 105 &&
              mode0->currentText() == QStringLiteral("PL automatic"),
          "camera mode is concise and readable in the narrow sidebar");
  require(camera1_card->geometry().top() -
              camera0_card->geometry().bottom() <= 12,
          "camera cards stay compact instead of absorbing vertical space");
  if (min_exposure->minimum() != 50) {
    std::cerr << "minimum exposure control floor: expected 50 us, got "
              << min_exposure->minimum() << " us\n";
    require(false,
            "minimum exposure control accepts the 50 us hardware floor");
  }
  require(!gain0->isEnabled(), "gain is disabled before opening a device");
  require(near(gain0->minimum(), 1.0) && near(gain0->maximum(), 124.0) &&
              near(gain0->singleStep(), 0.03125),
          "gain range and 1/32x step match SC130GS");
  require(near(gain0->value(), 1.0), "default sensor gain is 1x");
  panel.setCameraFps(1u);
  require(exposure0->maximum() == 995000,
          "1 FPS exposes the 995 ms manual ceiling");
  panel.setCameraFps(15u);
  require(exposure0->maximum() == 61666,
          "15 FPS exposes the derived manual ceiling");
  panel.setCameraFps(30u);
  require(exposure0->maximum() == 28333,
          "30 FPS exposes the 28.333 ms manual ceiling");

  prism::ExposureConfiguration loaded;
  loaded.gain_x1024 = {1024u, 2048u, 4096u, 126976u};
  prism::ExposureLimits loaded_limits;
  loaded_limits.min_exposure_time_us = 500u;
  loaded_limits.max_exposure_time_us = 20000u;
  loaded_limits.effective_max_exposure_time_us = 20000u;
  loaded_limits.min_gain_x1024 = 2048u;
  loaded_limits.max_gain_x1024 = 16384u;
  panel.setDeviceOpen(true);
  panel.setConfiguration(loaded, loaded_limits);
  require(!gain0->isEnabled() && near(gain0->value(), 2.0),
          "automatic camera shows read-back manual gain but disables it");
  require(min_exposure->value() == 500 && max_exposure->value() == 20000 &&
              near(min_gain->value(), 2.0) &&
              near(max_gain->value(), 16.0),
          "read-back automatic limits are shown");
  require(exposure0->minimum() == 500 && exposure0->maximum() == 20000 &&
              near(gain0->minimum(), 2.0) && near(gain0->maximum(), 16.0),
          "manual controls are clamped to the shared limits");

  mode0->setCurrentIndex(1);
  require(gain0->isEnabled() && exposure0->isEnabled(),
          "manual camera enables its exposure and gain controls");

  prism::ExposureConfiguration requested;
  prism::ExposureLimits requested_limits;
  bool apply_called = false;
  panel.on_apply = [&](const prism::ExposureConfiguration& configuration,
                       const prism::ExposureLimits& limits) {
    apply_called = true;
    requested = configuration;
    requested_limits = limits;
  };
  min_exposure->setValue(750);
  max_exposure->setValue(18000);
  min_gain->setValue(2.0);
  max_gain->setValue(8.0);
  gain0->setValue(3.03125);
  QPushButton* apply = panel.findChild<QPushButton*>(
      QStringLiteral("cameraExposureApplyButton"));
  require(apply != nullptr, "changing gain enables the apply button");
  apply->click();
  require(apply_called && requested.gain_x1024[0] == 3104u,
          "apply callback preserves exact x1024 gain");
  require(requested_limits.min_exposure_time_us == 750u &&
              requested_limits.max_exposure_time_us == 18000u &&
              requested_limits.effective_max_exposure_time_us == 18000u &&
              requested_limits.min_gain_x1024 == 2048u &&
              requested_limits.max_gain_x1024 == 8192u,
          "apply callback includes exposure and gain limits");
  require(requested.gain_x1024[1] == 2048u &&
              requested.gain_x1024[2] == 4096u &&
              requested.gain_x1024[3] == 8192u,
          "unchanged cameras retain valid gains and clamp to the new maximum");

  panel.setControlsLocked(true);
  require(!gain0->isEnabled(), "gain locks during conflicting operations");
  panel.setControlsLocked(false);
  auto* group = panel.findChild<QComboBox*>(QStringLiteral("cameraExposureGroupMode"));
  require(group != nullptr,"unified exposure option exists");
  group->setCurrentIndex(1);
  require(!mode0->isEnabled() && !exposure0->isEnabled() && !gain0->isEnabled(),
          "unified mode blocks per-camera manual settings");
  apply_called=false; apply->click();
  require(apply_called && requested.unified_automatic && requested.automatic_camera_mask==15,
          "unified apply forces all four cameras automatic");
  group->setCurrentIndex(0);
  require(mode0->isEnabled(),"independent controls recover");

  panel.setDeviceModel(prism::DeviceModel::Prism21312V0);
  loaded.automatic_camera_mask=0;
  loaded.unified_automatic=false;
  panel.setConfiguration(loaded,loaded_limits);
  auto* mode1=panel.findChild<QComboBox*>(QStringLiteral("camera1ExposureModeCombo"));
  auto* mode3=panel.findChild<QComboBox*>(QStringLiteral("camera3ExposureModeCombo"));
  group->setCurrentIndex(1);
  require(!mode0->isEnabled() && !mode3->isEnabled() && mode1->isEnabled(),
          "mixed unified exposure locks only global cameras cam0 and cam3");
  apply_called=false;apply->click();
  require(apply_called && requested.unified_automatic && requested.automatic_camera_mask==9,
          "mixed unified apply preserves manual RAW cameras");
  auto mixed_limits=loaded_limits;
  mixed_limits.max_gain_x1024=64u*1024u;
  panel.setConfiguration(loaded,mixed_limits);
  auto* gain1=panel.findChild<QDoubleSpinBox*>(QStringLiteral("camera1GainSpin"));
  auto* gain2=panel.findChild<QDoubleSpinBox*>(QStringLiteral("camera2GainSpin"));
  require(gain1->maximum()==28.0 && gain2->maximum()==28.0 &&
          gain1->singleStep()==0.0625 && gain0->maximum()==64.0,
          "mixed RAW cameras cap at28x without reducing global camera range");
  panel.setDeviceModel(prism::DeviceModel::Prism413GSV0);
  require(!apply->isEnabled(),"switching mixed to 413 invalidates old readback");

  panel.setDeviceModel(prism::DeviceModel::Prism413GSV0Mono);
  auto mono_limits = loaded_limits;
  mono_limits.min_exposure_time_us = 30;
  prism::ExposureConfiguration mono_config;
  mono_config.automatic_camera_mask = 0;
  mono_config.manual_exposure_time_us.fill(30);
  panel.setConfiguration(mono_config, mono_limits);
  require(min_exposure->minimum() == 30 && exposure0->minimum() == 30 &&
          exposure0->value() == 30, "Mono manual and automatic limits reach 30 us");
  exposure0->setValue(29);
  apply_called = false;
  apply->click();
  require(apply_called && requested.manual_exposure_time_us[0] == 30 &&
          requested_limits.min_exposure_time_us == 30, "Mono apply respects the floor");
  panel.setDeviceModel(prism::DeviceModel::Prism413GSV0);
  require(!apply->isEnabled() && min_exposure->minimum() == 50 &&
          exposure0->minimum() == 50, "413 rejects stale Mono limits");

  // The unit decision is explicit DeviceInfo, not a heuristic based on FPS.
  panel.setCameraFps(2u);
  require(exposure0->suffix() == QStringLiteral(" us"),
          "2 FPS alone never selects the 415RSV0 row unit");
  panel.setDeviceModel(prism::DeviceModel::Prism415RSV0);
  require(exposure0->suffix() == QStringLiteral(" rows") &&
              exposure0->singleStep() == 1 && !apply->isEnabled(),
          "415RSV0 changes units and invalidates the previous device readback");
  prism::ExposureConfiguration rows_config;
  rows_config.automatic_camera_mask = 0;
  rows_config.manual_exposure_time_us.fill(64000u);
  prism::ExposureLimits rows_limits;
  rows_limits.min_exposure_time_us = 188u;
  rows_limits.max_exposure_time_us = 995000u;
  rows_limits.effective_max_exposure_time_us = 495000u;
  panel.setConfiguration(rows_config, rows_limits);
  require(exposure0->value() == 1024 && exposure0->minimum() == 3 &&
              exposure0->maximum() == 7920 && min_exposure->value() == 3 &&
              max_exposure->value() == 15920 && !apply->isEnabled(),
          "readback uses whole rows and clean settings do not send rounded edits");
  for (int camera = 0; camera < 4; ++camera) {
    auto* input = panel.findChild<QSpinBox*>(QStringLiteral("camera%1ExposureSpin").arg(camera));
    require(input->suffix() == QStringLiteral(" rows") && input->singleStep() == 1,
            "all four manual fields use integer rows");
    input->setValue(1025 + camera);
  }
  apply_called = false;
  apply->click();
  require(apply_called && requested.manual_exposure_time_us ==
              std::array<uint32_t,4>{64063u,64125u,64188u,64250u} &&
              requested_limits.min_exposure_time_us == 188u &&
              requested_limits.max_exposure_time_us == 995000u,
          "odd and even rows preserve exact row identity through the legacy SDK wire");
  require(effective_max_label->text().contains(QStringLiteral("7920 rows")) &&
              !effective_max_label->text().contains(QStringLiteral(" us")),
          "effective limit is expressed in rows, not microseconds");
  panel.setDeviceModel(prism::DeviceModel::Prism415RSV0);
  require(exposure0->value() == 1025 && exposure0->isEnabled(),
          "periodic unchanged DeviceInfo does not erase user edits");
  rows_limits.effective_max_exposure_time_us = 128000u;
  panel.setCaptureActive(true);
  require(!gain0->isEnabled() && !mode0->isEnabled() &&
              !min_exposure->isEnabled() && !max_exposure->isEnabled() &&
              !min_gain->isEnabled() && !max_gain->isEnabled() &&
              exposure0->isEnabled() && exposure0->maximum() == 4096,
          "415RSV0 live controls expose bounded rows, not synchronous gain/limit changes");
  require(exposure0->value() == 1024,
          "starting live capture restores confirmed values, not stale unsent edits");
  exposure0->setValue(1025);
  apply_called = false;
  apply->click();
  require(apply_called && requested.manual_exposure_time_us[0] == 64063u &&
              requested.gain_x1024[0] == 1024u,
          "live row submission keeps manual 1x gain");
  panel.setCaptureActive(false);
  auto out_of_live_range = rows_config;
  out_of_live_range.manual_exposure_time_us.fill(312500u);
  auto wide_limits = rows_limits;
  wide_limits.effective_max_exposure_time_us = 495000u;
  panel.setConfiguration(out_of_live_range, wide_limits);
  panel.setCaptureActive(true);
  require(exposure0->value() == 5000 && !exposure0->isEnabled() &&
              !apply->isEnabled() && message->text().contains("preserved"),
          "live transition preserves unsupported readback without clamping or sending");
  panel.setCaptureActive(false);
  panel.setConfiguration(rows_config, rows_limits);
  require(exposure0->maximum() == 2048,
          "a stricter device readout limit wins over nominal frame-period limits");
  rows_config.manual_exposure_time_us[0] = 64001u;
  panel.setConfiguration(rows_config, rows_limits);
  require(!exposure0->isEnabled() && !apply->isEnabled() &&
              message->text().contains(QStringLiteral("incompatible")),
          "non-row readback is blocked, never silently rounded");
  rows_config.manual_exposure_time_us[0] = 128063u;
  panel.setConfiguration(rows_config, rows_limits);
  require(!exposure0->isEnabled() && !apply->isEnabled(),
          "out-of-range readback is blocked, not silently clamped to a different row");
  rows_config.manual_exposure_time_us.fill(64000u);
  rows_limits.effective_max_exposure_time_us = 995000u;
  panel.setCameraFps(1u);
  panel.setConfiguration(rows_config, rows_limits);
  // Every representable whole row survives the SDK adapter exactly.
  for (int rows = 3; rows <= 15920; ++rows) {
    exposure0->setValue(rows);
    if (rows == 1024) continue; // original clean setting intentionally disables Apply
    apply_called = false;
    apply->click();
    require(apply_called && requested.manual_exposure_time_us[0] ==
                static_cast<uint32_t>((rows * 125 + 1) / 2),
            "all representable row values round-trip exactly");
  }
  panel.setDeviceOpen(false);
  panel.setDeviceModel(prism::DeviceModel::Prism413GSV0);
  panel.setDeviceOpen(true);
  panel.setCameraFps(30u);
  panel.setConfiguration(loaded, loaded_limits);
  require(exposure0->suffix() == QStringLiteral(" us") &&
              exposure0->singleStep() == 10 && min_exposure->value() == 500,
          "disconnect and 413GSV0 reopen restore original microsecond controls");
  prism_viewer::common::setChineseUi(true);
  panel.setCameraFps(2u);
  panel.setDeviceModel(prism::DeviceModel::Prism415RSV0);
  rows_limits.effective_max_exposure_time_us = 495000u;
  panel.setConfiguration(rows_config, rows_limits);
  require(exposure0->suffix() == QString::fromUtf8(" 行") &&
              panel.findChild<QLabel*>(QStringLiteral("camera0ManualExposureLabel"))
                  ->text() == QString::fromUtf8("手动曝光行数"),
          "Chinese labels and integer-row suffixes match");
  if (argc == 2) {
    prism_viewer::ui::CameraExposurePanel chinese_panel;
    chinese_panel.setDeviceOpen(true);
    chinese_panel.setCameraFps(2u);
    chinese_panel.setDeviceModel(prism::DeviceModel::Prism415RSV0);
    chinese_panel.setConfiguration(rows_config, rows_limits);
    chinese_panel.resize(360, 1020);
    chinese_panel.show();
    QApplication::processEvents();
    auto* effective = chinese_panel.findChild<QLabel*>(QStringLiteral("cameraEffectiveMaxExposureLabel"));
    require(effective->height() >= effective->fontMetrics().boundingRect(
                QRect(0,0,effective->width(),1000), Qt::TextWordWrap, effective->text()).height(),
            "Chinese effective row ceiling is fully visible");
    require(chinese_panel.grab().save(QString::fromUtf8(argv[1])), "save row UI evidence");
  }

  std::cout << "camera exposure panel tests passed\n";
  return 0;
}
