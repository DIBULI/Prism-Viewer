#pragma once

#include "common/raw8_codec.hpp"
#include <QtCore/QByteArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonParseError>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>

namespace prism_viewer::dataset {

struct DatasetIdentity {
  std::string model = "413GSV0";
  bool defaulted = true;
  bool raw8_recording = false;
  bool mixed_recording = false;
  bool supportsExport() const {
    return model == "413GSV0" || model == "413GSV0-Mono" ||
           model == "415RSV0" || model == "21312V0";
  }
};

// Additive metadata: never infer a model from directory names or image sizes.
// Missing/empty declarations retain the legacy product interpretation (413GSV0).
// A4L is a read-compatible historical alias; never rewrite an existing dataset.
inline DatasetIdentity readDatasetIdentity(const std::filesystem::path& root) {
  DatasetIdentity result;
  const auto path = root / "dataset.info";
  if (!std::filesystem::exists(path)) return result;
  if (!std::filesystem::is_regular_file(path))
    throw std::runtime_error("dataset.info is not a regular file");
  std::ifstream input(path, std::ios::binary);
  if (!input) throw std::runtime_error("Cannot read dataset.info");
  constexpr int limit = 1024 * 1024;
  QByteArray bytes(limit + 1, '\0');
  input.read(bytes.data(), bytes.size());
  if (input.bad() || input.gcount() > limit)
    throw std::runtime_error("Unreadable or oversized dataset.info");
  bytes.resize(static_cast<int>(input.gcount()));
  if (bytes.startsWith("\xef\xbb\xbf")) bytes.remove(0,3);
  bytes = bytes.trimmed();
  QString declared, legacy;
  if (bytes.startsWith('{')) {
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(bytes, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject())
      throw std::runtime_error("Invalid JSON dataset.info");
    const auto object = doc.object();
    const auto field = [&object](const char* key) {
      const auto value = object.value(QLatin1String(key));
      if (!value.isUndefined() && !value.isString())
        throw std::runtime_error("Invalid dataset model field type");
      return value.toString().trimmed();
    };
    declared = field("device_model");
    legacy = field("model");
    result.raw8_recording = common::raw8Format(object.value(QStringLiteral("codec")).toString().toStdString()) != 0;
  } else {
    std::istringstream lines(bytes.toStdString());
    std::map<std::string, QString> models;
    for (std::string line; std::getline(lines, line);) {
      const auto value = QString::fromStdString(line).trimmed();
      if (value.startsWith('#')) continue;
      const auto separator = value.indexOf('=');
      if (separator < 0) continue;  // Full format validation is separate.
      const auto key = value.left(separator).trimmed().toStdString();
      if (key == "format") result.mixed_recording =
          value.mid(separator + 1).trimmed() == QStringLiteral("prism-mixed-dataset-v1");
      if (key == "codec") result.raw8_recording =
          common::raw8Format(value.mid(separator + 1).trimmed().toStdString()) != 0;
      if (key != "device_model" && key != "model") continue;
      if (!models.emplace(key, value.mid(separator + 1).trimmed()).second)
        throw std::runtime_error("Duplicate dataset model field");
    }
    declared = models["device_model"];
    legacy = models["model"];
  }
  const auto normalize = [](QString model) {
    if (model.compare(QStringLiteral("Prism-A4L"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("A4L"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("Prism-41M3"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("41M3"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("Prism-413GSV0"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("413GSV0"), Qt::CaseInsensitive) == 0)
      return QStringLiteral("413GSV0");
    if (model.compare(QStringLiteral("Prism-413GSV0-Mono"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("413GSV0-Mono"), Qt::CaseInsensitive) == 0)
      return QStringLiteral("413GSV0-Mono");
    if (model.compare(QStringLiteral("Prism-415RSV0"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("415RSV0"), Qt::CaseInsensitive) == 0)
      return QStringLiteral("415RSV0");
    if (model.compare(QStringLiteral("Prism-1315"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("1315"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("Prism-21312V0"), Qt::CaseInsensitive) == 0 ||
        model.compare(QStringLiteral("21312V0"), Qt::CaseInsensitive) == 0)
      return QStringLiteral("21312V0");
    if (model.size() > 64) throw std::runtime_error("Dataset model is too long");
    for (const auto c : model)
      if (!(c.isLetterOrNumber() || c == '-' || c == '_' || c == '.'))
        throw std::runtime_error("Invalid dataset model name");
    return model;  // Preserve unknown explicit models instead of relabeling A4L.
  };
  declared = normalize(declared);
  legacy = normalize(legacy);
  if (!declared.isEmpty() && !legacy.isEmpty() && declared != legacy)
    throw std::runtime_error("Conflicting dataset model fields");
  const auto model = declared.isEmpty() ? legacy : declared;
  if (!model.isEmpty()) {
    result.model = model.toStdString();
    result.defaulted = false;
  }
  if (result.model == "413GSV0-Mono" && (result.raw8_recording || result.mixed_recording))
    throw std::runtime_error("413GSV0-Mono expects a JPEG dataset");
  return result;
}

}  // namespace prism_viewer::dataset
