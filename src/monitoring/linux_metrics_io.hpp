#pragma once

#include "system_metrics_collector.hpp"
#include <QDir>
#include <QFile>

#include <cmath>

namespace Monitoring::LinuxMetricsIo {

inline QByteArray read(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

inline Bytes integer(const QByteArray &data)
{
    bool ok = false;
    const auto value = data.trimmed().toULongLong(&ok);
    return ok ? Bytes{value} : std::nullopt;
}

inline Value number(const QByteArray &data, double divisor = 1)
{
    bool ok = false;
    const auto value = data.trimmed().toDouble(&ok) / divisor;
    return ok && std::isfinite(value) ? Value{value} : std::nullopt;
}

inline QStringList directories(const QString &path, const QStringList &patterns)
{
    return QDir(path).entryList(patterns, QDir::Dirs | QDir::NoDotAndDotDot);
}

inline QString cleanName(const QByteArray &data)
{
    QString result = QString::fromUtf8(data).left(128);
    for (qsizetype i = 0; i < result.size(); ++i) {
        const QChar character = result.at(i);
        if (!character.isPrint() || character.category() == QChar::Other_Format) result[i] = QChar(' ');
    }
    return result.simplified();
}

}
