#pragma once
// Aurora mini: a small always-available player window.
//  v1 - narrow vertical strip: display (time, scrolling title, file info, small spectrum),
//       seek, transport, volume;
//  v2 - two rows: time + title, then transport, seek with a two-channel level bar, volume.
// Both can show the current playlist below the player (same filter proxy and selection as the
// main window, so filtering, sorting and Prev / Next behave exactly the same).
#include <QPointer>
#include <QTimer>
#include <QWidget>

class QLabel;
class QLineEdit;
class QMenu;
class QSlider;
class QSizeGrip;
class QToolButton;
class QTreeView;
class QVBoxLayout;
class PlaylistWidget;
class MarqueeLabel;
class MiniSpectrum;
class MiniLevels;

class MiniPlayer : public QWidget
{
    Q_OBJECT
public:
    explicit MiniPlayer(QWidget *parent = nullptr);

    void setVariant(int v);                  // 1 or 2
    int variant() const { return m_variant; }
    void setPlaylist(PlaylistWidget *w);     // playlist shown below the player
    void setPlaylistShown(bool on);
    bool playlistShown() const { return m_plShown; }
    void setOnTop(bool on);
    bool onTop() const { return m_onTop; }
    void setAddMenu(QMenu *m);
    void setContextMenu(QMenu *m) { m_ctx = m; }

    void setTrack(const QString &title, const QString &info);
    void setTime(qint64 posMs, qint64 durMs);
    void setPlaying(bool playing);
    void setVolume(int v);
    void refreshIcons();

    void saveSettings() const;
    void loadSettings();

public slots:
    void setLevels(const QVector<double> &peakDb, const QVector<double> &rmsDb);
    void setSpectrum(const QVector<float> &magnitudeDb, int sampleRate);
    void resetViz();
    void focusFilter();

signals:
    void prevRequested();
    void playPauseRequested();
    void stopRequested();
    void nextRequested();
    void seekRequested(qint64 ms);
    void volumeChanged(int v);
    void expandRequested();                  // back to the full window
    void closeRequested();
    void playRequested(PlaylistWidget *w, int proxyRow);
    void listMenuRequested(PlaylistWidget *w, const QPoint &globalPos);
    void filesDropped(const QStringList &paths);
    void onTopChanged(bool on);

protected:
    void mousePressEvent(QMouseEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
    void dragEnterEvent(QDragEnterEvent *e) override;
    void dropEvent(QDropEvent *e) override;
    void moveEvent(QMoveEvent *e) override;
    void resizeEvent(QResizeEvent *e) override;

private:
    void rebuild();
    void applySize();
    void updateCount();
    QString key(const char *name) const;

    int m_variant = 1;
    bool m_plShown = false;
    bool m_onTop = false;
    bool m_seeking = false;
    bool m_applying = false;
    bool m_loaded = false;
    QTimer m_countTimer;
    QPointer<PlaylistWidget> m_pl;
    QMenu *m_ctx = nullptr;

    QWidget *m_page = nullptr;               // rounded background, rebuilt per variant
    MarqueeLabel *m_title;
    QLabel *m_time, *m_info, *m_count;
    MiniSpectrum *m_spec;
    MiniLevels *m_levels;
    QSlider *m_seek, *m_vol;
    QToolButton *m_prev, *m_play, *m_stop, *m_next, *m_pin, *m_plBtn, *m_expand, *m_min, *m_close,
                *m_add, *m_remove, *m_search;
    QWidget *m_listBox;                      // filter + list + bottom bar
    QLineEdit *m_filter;
    QTreeView *m_list;
    QSizeGrip *m_grip;
    qint64 m_dur = 0;
    bool m_playing = false;
};
