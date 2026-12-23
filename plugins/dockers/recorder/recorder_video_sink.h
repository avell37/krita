/*
 *  SPDX-License-Identifier: LGPL-2.1-only
 */

#ifndef RECORDER_VIDEO_SINK_H
#define RECORDER_VIDEO_SINK_H

#include <QImage>
#include <QMap>
#include <QMutex>
#include <QSet>
#include <QSize>
#include <QString>
#include <QThread>
#include <QVector>

class QProcess;

/**
 * Streams the recorded frames straight into a video file using ffmpeg instead of storing every frame as a
 * separate image.
 *
 * Frames arrive from several writer threads in arbitrary order, so they are re-ordered by their index.
 * The most recent `delayFrames` frames are kept in memory and are not sent to the encoder yet: this lets
 * the recorder drop the frames of strokes that were undone (a video that is already encoded can't be edited).
 */
class RecorderVideoSink
{
public:
    RecorderVideoSink();
    ~RecorderVideoSink();

    RecorderVideoSink(const RecorderVideoSink &) = delete;
    RecorderVideoSink &operator=(const RecorderVideoSink &) = delete;

    /// Finds ffmpeg: the user configured path first, then the one that ships next to krita.exe
    static QString findFFMpeg(const QString &configuredPath);

    /// Frame size suitable for H.264: the long side is limited to `maxSide`, width is a multiple of 4, height is even
    static QSize videoSizeFor(const QSize &source, int maxSide);

    /// Scales the image into the video frame (keeping the aspect ratio) and converts it to RGB888
    static QImage fitToFrame(const QImage &source, const QSize &frameSize);

    /// How many frames are kept before they reach the encoder
    static int delayFramesFor(const QSize &frameSize, int undoLimit);

    bool open(const QString &ffmpegPath, const QString &outputFile, const QSize &frameSize, int fps, int delayFrames);
    bool isOpen() const;
    QSize frameSize() const;
    QString errorString() const;

    /// Announces that frames [firstIndex, firstIndex + count) are going to be pushed
    void expect(int firstIndex, int count);
    /// Thread safe. The image must already be the size of the video frame (see fitToFrame)
    void push(int index, const QImage &image);
    /// Removes the frames of an undone stroke; frames that already reached the encoder can't be removed
    void cancel(const QVector<int> &indices);
    bool isCancelled(int index) const;

    /// Sends the remaining frames, closes the video file and waits for the encoder
    bool finish();

private:
    void pump(bool flushAll);
    void writeToEncoder(const QImage &image);

    mutable QMutex mutex;
    QMap<int, QImage> arrived;
    QSet<int> inflight;
    QSet<int> cancelled;
    int delayFrames = 30;

    QSize size;
    QString outputFile;
    QString logFile;
    QString error;
    bool opened = false;

    QThread thread;
    QObject *context = nullptr;
    QProcess *process = nullptr; // lives in `thread`
};

#endif // RECORDER_VIDEO_SINK_H
