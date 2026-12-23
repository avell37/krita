/*
 *  SPDX-License-Identifier: LGPL-2.1-only
 */

#include "recorder_video_sink.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMutexLocker>
#include <QPainter>
#include <QProcess>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>

namespace
{
// Picks the best available H.264 encoder of this ffmpeg build and the matching quality arguments.
QStringList encoderArguments(const QString &ffmpeg)
{
    QProcess probe;
    probe.start(ffmpeg, {"-hide_banner", "-encoders"});
    QString encoders;
    if (probe.waitForFinished(15000)) {
        encoders = QString::fromLocal8Bit(probe.readAllStandardOutput());
    }

    if (encoders.contains(" libx264 ")) {
        return {"-c:v", "libx264", "-preset", "veryfast", "-crf", "20"};
    }
    if (encoders.contains(" libopenh264 ")) {
        return {"-c:v", "libopenh264", "-b:v", "8M"};
    }
    if (encoders.contains(" h264_mf ")) {
        return {"-c:v", "h264_mf", "-b:v", "8M"};
    }
    return {"-c:v", "mpeg4", "-q:v", "3"};
}
}

RecorderVideoSink::RecorderVideoSink() = default;

RecorderVideoSink::~RecorderVideoSink()
{
    if (opened) {
        finish();
    }
    if (thread.isRunning()) {
        thread.quit();
        thread.wait();
    }
    delete context;
}

QString RecorderVideoSink::findFFMpeg(const QString &configuredPath)
{
    if (!configuredPath.isEmpty() && QFileInfo::exists(configuredPath)) {
        return configuredPath;
    }

#ifdef Q_OS_WIN
    const QString bundled = QCoreApplication::applicationDirPath() + "/ffmpeg.exe";
#else
    const QString bundled = QCoreApplication::applicationDirPath() + "/ffmpeg";
#endif
    if (QFileInfo::exists(bundled)) {
        return bundled;
    }

    return QStandardPaths::findExecutable("ffmpeg");
}

QSize RecorderVideoSink::videoSizeFor(const QSize &source, int maxSide)
{
    qreal scale = 1.0;
    const int longSide = qMax(source.width(), source.height());
    if (maxSide > 0 && longSide > maxSide) {
        scale = static_cast<qreal>(maxSide) / longSide;
    }

    int w = qRound(source.width() * scale);
    int h = qRound(source.height() * scale);
    w = qMax(4, w - (w % 4)); // multiple of 4: RGB888 rows have no padding
    h = qMax(2, h - (h % 2)); // H.264 needs even dimensions
    return QSize(w, h);
}

QImage RecorderVideoSink::fitToFrame(const QImage &source, const QSize &frameSize)
{
    QImage out(frameSize, QImage::Format_RGB888);
    out.fill(Qt::white);

    if (source.isNull()) {
        return out;
    }

    const QImage scaled = source.size() == frameSize
        ? source
        : source.scaled(frameSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);

    QPainter painter(&out);
    painter.drawImage((frameSize.width() - scaled.width()) / 2,
                      (frameSize.height() - scaled.height()) / 2,
                      scaled);
    return out;
}

int RecorderVideoSink::delayFramesFor(const QSize &frameSize, int undoLimit)
{
    const qint64 frameBytes = qMax<qint64>(1, static_cast<qint64>(frameSize.width()) * frameSize.height() * 3);
    const qint64 memoryBudget = 600LL * 1024 * 1024;

    // an undo limit of 0 means "unlimited"
    const int wanted = 240;
    const int byMemory = static_cast<int>(qMax<qint64>(4, memoryBudget / frameBytes));
    return qBound(4, qMin(wanted, byMemory), 240);
}

bool RecorderVideoSink::open(const QString &ffmpegPath, const QString &outputFileName, const QSize &frameSize, int fps, int delay)
{
    if (opened) {
        return true;
    }

    size = frameSize;
    outputFile = outputFileName;
    logFile = outputFileName + ".log";
    delayFrames = qMax(1, delay);
    error.clear();
    arrived.clear();
    inflight.clear();
    cancelled.clear();

    QDir().mkpath(QFileInfo(outputFile).absolutePath());
    QFile::remove(outputFile);

    QStringList args = {
        "-hide_banner", "-loglevel", "error", "-y",
        "-f", "rawvideo", "-pix_fmt", "rgb24",
        "-video_size", QString("%1x%2").arg(size.width()).arg(size.height()),
        "-framerate", QString::number(qMax(1, fps)),
        "-i", "pipe:0",
        "-an"
    };
    args += encoderArguments(ffmpegPath);
    args += {"-pix_fmt", "yuv420p", "-movflags", "+faststart", outputFile};

    if (!context) {
        context = new QObject();
        context->moveToThread(&thread);
    }
    thread.start();

    bool started = false;
    QMetaObject::invokeMethod(context, [&]() {
        process = new QProcess();
        process->setProgram(ffmpegPath);
        process->setArguments(args);
        process->setStandardOutputFile(QProcess::nullDevice());
        process->setStandardErrorFile(logFile);
        process->start();
        started = process->waitForStarted(15000);
        if (!started) {
            delete process;
            process = nullptr;
        }
    }, Qt::BlockingQueuedConnection);

    if (!started) {
        error = QString("Unable to start ffmpeg: %1").arg(ffmpegPath);
        thread.quit();
        thread.wait();
        return false;
    }

    opened = true;
    return true;
}

bool RecorderVideoSink::isOpen() const
{
    QMutexLocker lock(&mutex);
    return opened;
}

QSize RecorderVideoSink::frameSize() const
{
    return size;
}

QString RecorderVideoSink::errorString() const
{
    QMutexLocker lock(&mutex);
    return error;
}

void RecorderVideoSink::expect(int firstIndex, int count)
{
    QMutexLocker lock(&mutex);
    for (int i = 0; i < count; ++i) {
        inflight.insert(firstIndex + i);
    }
}

void RecorderVideoSink::push(int index, const QImage &image)
{
    QMutexLocker lock(&mutex);
    inflight.remove(index);

    if (!opened || cancelled.contains(index)) {
        pump(false);
        return;
    }

    arrived.insert(index, image);
    pump(false);
}

void RecorderVideoSink::cancel(const QVector<int> &indices)
{
    QMutexLocker lock(&mutex);
    Q_FOREACH (int index, indices) {
        cancelled.insert(index);
        inflight.remove(index);
        arrived.remove(index);
    }
    pump(false);
}

bool RecorderVideoSink::isCancelled(int index) const
{
    QMutexLocker lock(&mutex);
    return cancelled.contains(index);
}

void RecorderVideoSink::pump(bool flushAll)
{
    // mutex must be locked by the caller
    while (!arrived.isEmpty() && (flushAll || arrived.size() > delayFrames)) {
        const int index = arrived.firstKey();

        if (!flushAll) {
            // never send a frame while an older one is still being produced
            bool olderInFlight = false;
            Q_FOREACH (int pending, inflight) {
                if (pending < index) {
                    olderInFlight = true;
                    break;
                }
            }
            if (olderInFlight) {
                break;
            }
        }

        const QImage image = arrived.take(index);
        writeToEncoder(image);
    }
}

void RecorderVideoSink::writeToEncoder(const QImage &image)
{
    QByteArray data;
    if (image.bytesPerLine() == image.width() * 3) {
        data = QByteArray(reinterpret_cast<const char *>(image.constBits()), static_cast<int>(image.sizeInBytes()));
    } else {
        data.reserve(image.width() * image.height() * 3);
        for (int y = 0; y < image.height(); ++y) {
            data.append(reinterpret_cast<const char *>(image.constScanLine(y)), image.width() * 3);
        }
    }

    QProcess **processPtr = &process;
    QMetaObject::invokeMethod(context, [processPtr, data]() {
        QProcess *p = *processPtr;
        if (p && p->state() == QProcess::Running) {
            p->write(data);
        }
    }, Qt::QueuedConnection);
}

bool RecorderVideoSink::finish()
{
    QMutexLocker lock(&mutex);
    if (!opened) {
        return false;
    }

    inflight.clear();
    pump(true);
    opened = false;

    bool ok = false;
    QMetaObject::invokeMethod(context, [&]() {
        if (!process) {
            return;
        }
        // let the encoder consume everything we queued
        while (process->state() == QProcess::Running && process->bytesToWrite() > 0) {
            if (!process->waitForBytesWritten(60000)) {
                break;
            }
        }
        process->closeWriteChannel();
        const bool finished = process->waitForFinished(180000);
        ok = finished && process->exitStatus() == QProcess::NormalExit && process->exitCode() == 0;
        if (!finished) {
            process->kill();
            process->waitForFinished(5000);
        }
        delete process;
        process = nullptr;
    }, Qt::BlockingQueuedConnection);

    thread.quit();
    thread.wait();

    if (ok) {
        QFile::remove(logFile);
    } else {
        error = QString("ffmpeg failed, see %1").arg(logFile);
    }
    return ok;
}
