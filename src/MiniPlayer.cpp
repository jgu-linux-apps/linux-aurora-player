#include "MiniPlayer.h"
#include "AuroraTheme.h"
#include "PlaylistModel.h"
#include "PlaylistWidget.h"
#include "TransportIcons.h"

#include <QApplication>
#include <QContextMenuEvent>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QPainter>
#include <QSettings>
#include <QShortcut>
#include <QSizeGrip>
#include <QSlider>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWindow>
#include <algorithm>
#include <cmath>

namespace {

bool isDark(const QWidget *w) { return w->palette().window().color().lightness() < 128; }

QString fmt(qint64 ms)
{
    if (ms < 0) ms = 0;
    const qint64 s = ms / 1000;
    return s >= 3600 ? QStringLiteral("%1:%2:%3").arg(s / 3600).arg(s / 60 % 60, 2, 10, QChar('0')).arg(s % 60, 2, 10, QChar('0'))
                     : QStringLiteral("%1:%2").arg(s / 60).arg(s % 60, 2, 10, QChar('0'));
}

} // namespace

// Title that scrolls slowly when it does not fit (pauses at both ends).
class MarqueeLabel : public QWidget
{
public:
    explicit MarqueeLabel(QWidget *parent = nullptr) : QWidget(parent)
    {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_timer.setInterval(40);
        connect(&m_timer, &QTimer::timeout, this, [this] {
            const int over = fontMetrics().horizontalAdvance(m_text) - width();
            if (over <= 0) { m_off = 0; m_timer.stop(); update(); return; }
            if (m_wait > 0) { --m_wait; return; }
            m_off += m_dir;
            if (m_off >= over || m_off <= 0) { m_dir = -m_dir; m_wait = 40; m_off = std::clamp(m_off, 0, over); }
            update();
        });
    }
    void setText(const QString &t)
    {
        if (t == m_text) return;
        m_text = t; m_off = 0; m_dir = 1; m_wait = 40;
        setToolTip(t);
        check();
        update();
    }
    QSize sizeHint() const override { return QSize(120, fontMetrics().height() + 2); }
    QSize minimumSizeHint() const override { return QSize(40, fontMetrics().height() + 2); }
protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setPen(palette().windowText().color());
        p.drawText(rect().adjusted(-m_off, 0, 10000, 0), Qt::AlignVCenter | Qt::AlignLeft, m_text);
    }
    void resizeEvent(QResizeEvent *) override { check(); }
private:
    void check()
    {
        if (fontMetrics().horizontalAdvance(m_text) > width()) { if (!m_timer.isActive()) m_timer.start(); }
        else { m_timer.stop(); m_off = 0; }
    }
    QString m_text;
    QTimer m_timer;
    int m_off = 0, m_dir = 1, m_wait = 40;
};

// A few log-spaced bars (60 Hz ... 16 kHz) with a quick fall.
class MiniSpectrum : public QWidget
{
public:
    explicit MiniSpectrum(QWidget *parent = nullptr) : QWidget(parent), m_bar(14, 0.0)
    {
        setFixedSize(14 * 4 + 2, 26);
        m_timer.setInterval(33);
        connect(&m_timer, &QTimer::timeout, this, [this] {
            bool any = false;
            for (double &b : m_bar) { b = std::max(0.0, b - 0.06); any = any || b > 0; }
            update();
            if (!any) m_timer.stop();
        });
    }
    void setSpectrum(const QVector<float> &db, int sr)
    {
        if (db.isEmpty() || sr <= 0) return;
        const int n = int(m_bar.size());
        const double binHz = sr / 2.0 / db.size();
        for (int k = 0; k < n; ++k) {
            const double f0 = 60.0 * std::pow(16000.0 / 60.0, double(k) / n);
            const double f1 = 60.0 * std::pow(16000.0 / 60.0, double(k + 1) / n);
            int i0 = std::clamp(int(f0 / binHz), 0, int(db.size()) - 1);
            int i1 = std::clamp(int(f1 / binHz), i0, int(db.size()) - 1);
            float m = -200.f;
            for (int i = i0; i <= i1; ++i) m = std::max(m, db[i]);
            const double v = std::clamp((m + 70.0) / 70.0, 0.0, 1.0);
            m_bar[k] = std::max(m_bar[k], v);
        }
        if (!m_timer.isActive()) m_timer.start();
        update();
    }
    void reset() { std::fill(m_bar.begin(), m_bar.end(), 0.0); update(); }
protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const Aurora::Colors c = Aurora::colors(isDark(this));
        for (int k = 0; k < int(m_bar.size()); ++k) {
            const int h = std::max(1, int(m_bar[k] * height()));
            p.fillRect(QRect(1 + k * 4, height() - h, 3, h), k % 2 ? c.acc : c.acc2);
        }
    }
private:
    QVector<double> m_bar;
    QTimer m_timer;
};

// Two thin horizontal level bars (left / right), -48 ... 0 dB.
class MiniLevels : public QWidget
{
public:
    explicit MiniLevels(QWidget *parent = nullptr) : QWidget(parent), m_v(2, 0.0)
    {
        setFixedHeight(3);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        m_timer.setInterval(33);
        connect(&m_timer, &QTimer::timeout, this, [this] {
            bool any = false;
            for (double &v : m_v) { v = std::max(0.0, v - 0.04); any = any || v > 0; }
            update();
            if (!any) m_timer.stop();
        });
    }
    void setLevels(const QVector<double> &peakDb)
    {
        for (int i = 0; i < 2 && !peakDb.isEmpty(); ++i) {
            const double d = peakDb[std::min<int>(i, peakDb.size() - 1)];
            m_v[i] = std::max(m_v[i], std::clamp((d + 48.0) / 48.0, 0.0, 1.0));
        }
        if (!m_timer.isActive()) m_timer.start();
        update();
    }
    void reset() { m_v = {0.0, 0.0}; update(); }
protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        const Aurora::Colors c = Aurora::colors(isDark(this));
        const int half = (width() - 3) / 2;
        for (int i = 0; i < 2; ++i) {
            const QRect r(i * (half + 3), 0, half, height());
            p.fillRect(r, c.cardAlt);
            p.fillRect(QRect(r.left(), 0, int(r.width() * m_v[i]), height()), m_v[i] > 0.97 ? QColor("#e5484d") : c.acc2);
        }
    }
private:
    QVector<double> m_v;
    QTimer m_timer;
};

// ================================================================== MiniPlayer
MiniPlayer::MiniPlayer(QWidget *parent) : QWidget(parent, Qt::Window | Qt::FramelessWindowHint)
{
    setWindowTitle(QStringLiteral("Linux Aurora Player"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAcceptDrops(true);

    auto mkBtn = [this](const QString &tip, const QString &text = {}, bool checkable = false) {
        auto *b = new QToolButton(this);
        b->setObjectName("miniBtn");
        b->setToolTip(tip);
        b->setText(text);
        b->setAutoRaise(true);
        b->setCheckable(checkable);
        b->setFocusPolicy(Qt::NoFocus);
        b->setCursor(Qt::PointingHandCursor);
        return b;
    };
    m_prev = mkBtn(tr("Previous (within filter)"));
    m_play = mkBtn(tr("Play / Pause"));
    m_stop = mkBtn(tr("Stop"));
    m_next = mkBtn(tr("Next (within filter)"));
    m_pin = mkBtn(tr("Always on top"), QStringLiteral("📌"), true);
    m_plBtn = mkBtn(tr("Show / hide playlist (Ctrl+L)"), QStringLiteral("☰"), true);
    m_expand = mkBtn(tr("Full window (Ctrl+M)"), QStringLiteral("⤢"));
    m_min = mkBtn(tr("Minimise"), QStringLiteral("–"));
    m_close = mkBtn(tr("Close"), QStringLiteral("✕"));
    m_close->setObjectName("miniClose");
    m_add = mkBtn(tr("Add files… (arrow: more)"), QStringLiteral("+"));
    m_remove = mkBtn(tr("Remove selected"), QStringLiteral("−"));
    m_search = mkBtn(tr("Find / filter (Ctrl+F)"), QStringLiteral("⌕"), true);
    for (QToolButton *b : {m_prev, m_play, m_stop, m_next}) b->setIconSize(QSize(18, 18));

    m_title = new MarqueeLabel(this);
    m_time = new QLabel(QStringLiteral("0:00"), this);
    m_time->setObjectName("miniTime");
    m_time->setCursor(Qt::PointingHandCursor);
    m_time->setToolTip(tr("Elapsed time"));
    m_info = new QLabel(this);
    m_info->setObjectName("muted");
    m_spec = new MiniSpectrum(this);
    m_levels = new MiniLevels(this);
    m_seek = new QSlider(Qt::Horizontal, this);
    m_seek->setFocusPolicy(Qt::NoFocus);
    m_seek->setRange(0, 0);
    m_vol = new QSlider(Qt::Horizontal, this);
    m_vol->setFocusPolicy(Qt::NoFocus);
    m_vol->setRange(0, 100);
    m_vol->setToolTip(tr("Volume"));
    m_count = new QLabel(this);
    m_count->setObjectName("muted");

    m_filter = new QLineEdit(this);
    m_filter->setObjectName("miniFilter");
    m_filter->setClearButtonEnabled(true);
    m_filter->setPlaceholderText(tr("Filter (several words = all must match)"));
    m_filter->hide();
    m_list = new QTreeView(this);
    m_list->setRootIsDecorated(false);
    m_list->setItemsExpandable(false);
    m_list->setUniformRowHeights(true);
    m_list->setAllColumnsShowFocus(true);
    m_list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_list->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_list->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_list->setContextMenuPolicy(Qt::CustomContextMenu);
    m_list->setMouseTracking(true);
    m_list->header()->setStretchLastSection(false);
    m_list->header()->setSectionsClickable(true);
    m_list->header()->setContextMenuPolicy(Qt::CustomContextMenu);
    m_grip = new QSizeGrip(this);

    m_listBox = new QWidget(this);
    {
        auto *l = new QVBoxLayout(m_listBox);
        l->setContentsMargins(8, 4, 8, 0);
        l->setSpacing(4);
        l->addWidget(m_filter);
        l->addWidget(m_list, 1);
        auto *bar = new QHBoxLayout;
        bar->setSpacing(4);
        bar->addWidget(m_add);
        bar->addWidget(m_remove);
        bar->addWidget(m_search);
        bar->addStretch(1);
        bar->addWidget(m_count);
        bar->addWidget(m_grip, 0, Qt::AlignBottom | Qt::AlignRight);
        l->addLayout(bar);
    }

    connect(m_prev, &QToolButton::clicked, this, &MiniPlayer::prevRequested);
    connect(m_play, &QToolButton::clicked, this, &MiniPlayer::playPauseRequested);
    connect(m_stop, &QToolButton::clicked, this, &MiniPlayer::stopRequested);
    connect(m_next, &QToolButton::clicked, this, &MiniPlayer::nextRequested);
    connect(m_expand, &QToolButton::clicked, this, &MiniPlayer::expandRequested);
    connect(m_close, &QToolButton::clicked, this, &MiniPlayer::closeRequested);
    connect(m_min, &QToolButton::clicked, this, &QWidget::showMinimized);
    connect(m_pin, &QToolButton::toggled, this, [this](bool on) { setOnTop(on); emit onTopChanged(on); });
    connect(m_plBtn, &QToolButton::toggled, this, [this](bool on) { setPlaylistShown(on); });
    connect(m_vol, &QSlider::valueChanged, this, &MiniPlayer::volumeChanged);
    connect(m_seek, &QSlider::sliderPressed, this, [this] { m_seeking = true; });
    connect(m_seek, &QSlider::sliderMoved, this, [this](int v) { m_time->setText(fmt(v)); });
    connect(m_seek, &QSlider::sliderReleased, this, [this] {
        m_seeking = false;
        emit seekRequested(m_seek->value());
    });
    connect(m_remove, &QToolButton::clicked, this, [this] { if (m_pl) m_pl->removeSelected(); });
    connect(m_search, &QToolButton::toggled, this, [this](bool on) {
        m_filter->setVisible(on);
        if (on) { m_filter->setFocus(); m_filter->selectAll(); }
        else if (m_pl) m_pl->setFilterText(QString());
    });
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString &t) {
        if (m_pl && m_pl->filterText() != t) m_pl->setFilterText(t);
        updateCount();
    });
    connect(m_filter, &QLineEdit::returnPressed, this, [this] {
        if (m_pl && m_pl->proxy()->rowCount() > 0) { emit playRequested(m_pl, 0); m_list->setFocus(); }
    });
    auto *esc = new QShortcut(QKeySequence(Qt::Key_Escape), m_filter);
    esc->setContext(Qt::WidgetShortcut);
    connect(esc, &QShortcut::activated, this, [this] {
        if (m_filter->text().isEmpty()) m_search->setChecked(false); else m_filter->clear();
    });
    auto *find = new QShortcut(QKeySequence::Find, this);
    connect(find, &QShortcut::activated, this, &MiniPlayer::focusFilter);
    auto *plKey = new QShortcut(QKeySequence("Ctrl+L"), this);
    connect(plKey, &QShortcut::activated, m_plBtn, &QToolButton::toggle);
    auto *del = new QShortcut(QKeySequence::Delete, m_list);
    del->setContext(Qt::WidgetShortcut);
    connect(del, &QShortcut::activated, this, [this] { if (m_pl) m_pl->removeSelected(); });

    connect(m_list, &QAbstractItemView::activated, this, [this](const QModelIndex &i) {
        if (m_pl) emit playRequested(m_pl, i.row());
    });
    connect(m_list, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        if (m_pl) emit listMenuRequested(m_pl, m_list->viewport()->mapToGlobal(pos));
    });
    QHeaderView *hdr = m_list->header();
    connect(hdr, &QHeaderView::sectionClicked, this, [this](int c) {
        if (!m_pl) return;
        m_pl->sortBy(c);
        m_list->header()->setSortIndicatorShown(m_pl->sortColumn() >= 0);
        if (m_pl->sortColumn() >= 0) m_list->header()->setSortIndicator(m_pl->sortColumn(), m_pl->sortOrder());
    });
    connect(hdr, &QWidget::customContextMenuRequested, this, [this, hdr](const QPoint &pos) {
        if (!m_pl) return;
        QMenu menu;                                        // choose which columns are visible
        for (int c = 0; c < PlaylistModel::ColCount; ++c) {
            QAction *a = menu.addAction(m_pl->model()->headerData(c, Qt::Horizontal, Qt::DisplayRole).toString());
            a->setCheckable(true);
            a->setChecked(!hdr->isSectionHidden(c));
            a->setEnabled(c != PlaylistModel::ColTitle);
            a->setData(c);
        }
        if (QAction *r = menu.exec(hdr->mapToGlobal(pos)))
            hdr->setSectionHidden(r->data().toInt(), !r->isChecked());
    });

    m_countTimer.setSingleShot(true);
    m_countTimer.setInterval(300);                 // metadata arrive in bursts: recount the total time once
    connect(&m_countTimer, &QTimer::timeout, this, &MiniPlayer::updateCount);
    rebuild();
}

QString MiniPlayer::key(const char *name) const
{
    return QStringLiteral("mini/v%1/%2").arg(m_variant).arg(QLatin1String(name));
}

void MiniPlayer::setAddMenu(QMenu *m)
{
    m_add->setMenu(m);
    m_add->setPopupMode(QToolButton::InstantPopup);
}

// Build the layout of the current variant. The persistent widgets are moved into a new page;
// the old page (only layouts and spacers left) is deleted.
void MiniPlayer::rebuild()
{
    QWidget *old = m_page;
    for (QWidget *w : std::initializer_list<QWidget *>{m_title, m_time, m_info, m_spec, m_levels, m_seek, m_vol,
                                                       m_prev, m_play, m_stop, m_next, m_pin, m_plBtn, m_expand,
                                                       m_min, m_close, m_listBox})
        w->setParent(this);
    delete old;

    m_page = new QWidget(this);
    m_page->setObjectName("miniPage");
    auto *outer = qobject_cast<QVBoxLayout *>(layout());
    if (!outer) outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->addWidget(m_page);

    auto *pageLay = new QVBoxLayout(m_page);
    pageLay->setContentsMargins(0, 0, 0, 6);
    pageLay->setSpacing(0);
    auto *player = new QVBoxLayout;
    auto *volIcon = new QLabel(QStringLiteral("🔊"), m_page);
    volIcon->setObjectName("muted");

    if (m_variant == 1) {
        auto *head = new QHBoxLayout;
        head->setContentsMargins(10, 4, 6, 4);
        head->setSpacing(2);
        auto *name = new QLabel(tr("Aurora mini"), m_page);
        name->setObjectName("muted");
        head->addWidget(name);
        head->addStretch(1);
        for (QToolButton *b : {m_pin, m_plBtn, m_expand, m_min, m_close}) head->addWidget(b);
        auto *headBox = new QWidget(m_page);
        headBox->setObjectName("miniHead");
        headBox->setLayout(head);
        pageLay->addWidget(headBox);

        auto *disp = new QFrame(m_page);
        disp->setObjectName("miniDisplay");
        auto *dl = new QHBoxLayout(disp);
        dl->setContentsMargins(8, 6, 8, 6);
        dl->setSpacing(8);
        m_time->setProperty("big", true);
        dl->addWidget(m_time);
        auto *txt = new QVBoxLayout;
        txt->setSpacing(0);
        txt->addWidget(m_title);
        txt->addWidget(m_info);
        dl->addLayout(txt, 1);
        dl->addWidget(m_spec, 0, Qt::AlignVCenter);
        m_info->show();
        m_spec->show();
        m_levels->hide();

        player->setContentsMargins(10, 8, 10, 4);
        player->setSpacing(6);
        player->addWidget(disp);
        player->addWidget(m_seek);
        auto *tr = new QHBoxLayout;
        tr->setSpacing(2);
        for (QToolButton *b : {m_prev, m_play, m_stop, m_next}) tr->addWidget(b);
        tr->addSpacing(8);
        tr->addWidget(volIcon);
        tr->addWidget(m_vol, 1);
        player->addLayout(tr);
    } else {
        m_time->setProperty("big", false);
        m_info->hide();
        m_spec->hide();
        m_levels->show();
        player->setContentsMargins(12, 8, 8, 4);
        player->setSpacing(6);
        auto *r1 = new QHBoxLayout;
        r1->setSpacing(8);
        r1->addWidget(m_time);
        r1->addWidget(m_title, 1);
        for (QToolButton *b : {m_pin, m_plBtn, m_expand, m_close}) r1->addWidget(b);
        m_min->hide();
        auto *r2 = new QHBoxLayout;
        r2->setSpacing(2);
        for (QToolButton *b : {m_prev, m_play, m_stop, m_next}) r2->addWidget(b);
        auto *seekCol = new QVBoxLayout;
        seekCol->setSpacing(3);
        seekCol->addWidget(m_seek);
        seekCol->addWidget(m_levels);
        r2->addSpacing(6);
        r2->addLayout(seekCol, 1);
        r2->addSpacing(6);
        r2->addWidget(volIcon);
        m_vol->setFixedWidth(60);
        r2->addWidget(m_vol);
        player->addLayout(r1);
        player->addLayout(r2);
    }
    if (m_variant == 1) { m_vol->setMinimumWidth(40); m_vol->setMaximumWidth(QWIDGETSIZE_MAX); m_min->show(); }
    pageLay->addLayout(player);
    pageLay->addWidget(m_listBox, 1);
    m_time->style()->unpolish(m_time);
    m_time->style()->polish(m_time);
    for (QWidget *w : m_page->findChildren<QWidget *>()) if (w != m_listBox && !m_listBox->isAncestorOf(w) && w != m_min) w->show();
    if (m_variant == 1) m_levels->hide(); else { m_info->hide(); m_spec->hide(); }
    m_listBox->setVisible(m_plShown);
    refreshIcons();
}

void MiniPlayer::setVariant(int v)
{
    v = v == 2 ? 2 : 1;
    if (v == m_variant && m_loaded) { applySize(); return; }
    if (isVisible() && m_loaded) saveSettings();
    m_variant = v;
    rebuild();
    loadSettings();
}

void MiniPlayer::applySize()
{
    m_applying = true;
    const int w = m_variant == 1 ? 300 : 390;
    layout()->activate();
    const int playerH = m_page->layout()->minimumSize().height() - (m_plShown ? m_listBox->minimumSizeHint().height() : 0);
    if (m_plShown) {
        setMinimumSize(w - 40, playerH + 160);
        setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        QSettings s;
        const int h = s.value(key("height"), playerH + 260).toInt();
        const int ww = s.value(key("width"), w).toInt();
        resize(std::max(ww, w - 40), std::max(h, playerH + 160));
    } else {
        QSettings s;
        const int ww = s.value(key("width"), w).toInt();
        setMinimumSize(w - 40, 0);
        setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        adjustSize();
        const int h = minimumSizeHint().height();
        setFixedHeight(h);
        setMinimumWidth(w - 40);
        setMaximumWidth(QWIDGETSIZE_MAX);
        resize(std::max(ww, w - 40), h);
    }
    m_applying = false;
}

void MiniPlayer::setPlaylistShown(bool on)
{
    if (m_plShown && !on && isVisible()) {           // remember the height before folding
        QSettings s;
        s.setValue(key("height"), height());
    }
    m_plShown = on;
    { const QSignalBlocker b(m_plBtn); m_plBtn->setChecked(on); }
    m_listBox->setVisible(on);
    QSettings().setValue(key("playlist"), on);
    applySize();
}

void MiniPlayer::setOnTop(bool on)
{
    if (on == m_onTop) return;
    m_onTop = on;
    { const QSignalBlocker b(m_pin); m_pin->setChecked(on); }
    const bool vis = isVisible();
    const QPoint p = pos();
    setWindowFlag(Qt::WindowStaysOnTopHint, on);     // re-creates the native window
    if (vis) { move(p); show(); }
}

void MiniPlayer::setPlaylist(PlaylistWidget *w)
{
    if (w == m_pl) return;
    const QByteArray state = m_list->header()->saveState();
    if (m_pl) disconnect(m_pl, nullptr, this, nullptr);
    m_pl = w;
    if (!w) { m_list->setModel(nullptr); updateCount(); return; }
    m_list->setModel(w->proxy());
    m_list->setSelectionModel(w->view()->selectionModel());   // same selection: menus, Delete work alike
    QSettings s;
    const QByteArray saved = s.value(QStringLiteral("mini/header")).toByteArray();
    if (!state.isEmpty() && m_list->header()->count() > 0 && !saved.isEmpty()) m_list->header()->restoreState(state);
    else if (!saved.isEmpty()) m_list->header()->restoreState(saved);
    else {
        m_list->header()->setSectionResizeMode(QHeaderView::Interactive);
        for (int c : {PlaylistModel::ColAlbum, PlaylistModel::ColYear, PlaylistModel::ColType})
            m_list->header()->setSectionHidden(c, true);
        m_list->setColumnWidth(PlaylistModel::ColTitle, 140);
        m_list->setColumnWidth(PlaylistModel::ColArtist, 90);
        m_list->setColumnWidth(PlaylistModel::ColTime, 46);
    }
    m_list->header()->setSortIndicatorShown(w->sortColumn() >= 0);
    if (w->sortColumn() >= 0) m_list->header()->setSortIndicator(w->sortColumn(), w->sortOrder());
    { const QSignalBlocker b(m_filter); m_filter->setText(w->filterText()); }
    if (!w->filterText().isEmpty()) { const QSignalBlocker b(m_search); m_search->setChecked(true); m_filter->show(); }
    connect(w, &PlaylistWidget::filterTextChanged, this, [this](const QString &t) {
        if (m_filter->text() != t) { const QSignalBlocker b(m_filter); m_filter->setText(t); }
        updateCount();
    });
    auto *px = w->proxy();
    connect(px, &QAbstractItemModel::rowsInserted, this, &MiniPlayer::updateCount);
    connect(px, &QAbstractItemModel::rowsRemoved, this, &MiniPlayer::updateCount);
    connect(px, &QAbstractItemModel::modelReset, this, &MiniPlayer::updateCount);
    connect(px, &QAbstractItemModel::dataChanged, this, [this] { if (!m_countTimer.isActive()) m_countTimer.start(); });
    m_list->header()->setSectionResizeMode(PlaylistModel::ColTitle, QHeaderView::Stretch);
    updateCount();
}

void MiniPlayer::updateCount()
{
    if (!m_pl) { m_count->clear(); return; }
    const int shown = m_pl->proxy()->rowCount(), total = m_pl->model()->rowCount();
    qint64 ms = 0;
    for (int r = 0; r < shown; ++r)
        ms += std::max<qint64>(0, m_pl->proxy()->index(r, PlaylistModel::ColTime).data(PlaylistModel::SortRole).toLongLong());
    QString n = shown == total ? tr("Tracks: %1").arg(total) : tr("Tracks: %1 / %2").arg(shown).arg(total);
    if (ms > 0) n += QStringLiteral(" · ") + fmt(ms);
    m_count->setText(n);
}

void MiniPlayer::focusFilter()
{
    if (!m_plShown) setPlaylistShown(true);
    m_search->setChecked(true);
    m_filter->setFocus();
    m_filter->selectAll();
}

void MiniPlayer::setTrack(const QString &title, const QString &info)
{
    m_title->setText(title);
    m_info->setText(info);
}

void MiniPlayer::setTime(qint64 posMs, qint64 durMs)
{
    m_dur = durMs;
    if (m_seeking) return;
    m_seek->setRange(0, int(std::min<qint64>(std::max<qint64>(durMs, 0), INT_MAX)));
    m_seek->setValue(int(std::min<qint64>(posMs, INT_MAX)));
    m_time->setText(fmt(posMs));
    m_time->setToolTip(durMs > 0 ? fmt(posMs) + QStringLiteral(" / ") + fmt(durMs) : QString());
}

void MiniPlayer::setPlaying(bool playing)
{
    m_playing = playing;
    refreshIcons();
}

void MiniPlayer::setVolume(int v)
{
    const QSignalBlocker b(m_vol);
    m_vol->setValue(v);
}

void MiniPlayer::refreshIcons()
{
    using namespace TransportIcons;
    const QPalette pal = palette();
    const qreal dpr = devicePixelRatioF();
    m_prev->setIcon(make(Prev, pal, 18, dpr));
    m_play->setIcon(make(m_playing ? Pause : Play, pal, 18, dpr));
    m_stop->setIcon(make(Stop, pal, 18, dpr));
    m_next->setIcon(make(Next, pal, 18, dpr));
}

void MiniPlayer::setLevels(const QVector<double> &peakDb, const QVector<double> &)
{
    if (isVisible() && m_variant == 2) m_levels->setLevels(peakDb);
}

void MiniPlayer::setSpectrum(const QVector<float> &db, int sr)
{
    if (isVisible() && m_variant == 1) m_spec->setSpectrum(db, sr);
}

void MiniPlayer::resetViz()
{
    m_spec->reset();
    m_levels->reset();
    m_seek->setRange(0, 0);
    m_time->setText(QStringLiteral("0:00"));
}

void MiniPlayer::saveSettings() const
{
    QSettings s;
    s.setValue(QStringLiteral("mini/pos"), pos());
    s.setValue(key("width"), width());
    if (m_plShown) s.setValue(key("height"), height());
    s.setValue(key("playlist"), m_plShown);
    s.setValue(QStringLiteral("mini/onTop"), m_onTop);
    if (m_pl) s.setValue(QStringLiteral("mini/header"), m_list->header()->saveState());
}

void MiniPlayer::loadSettings()
{
    m_loaded = true;
    QSettings s;
    m_plShown = s.value(key("playlist"), false).toBool();
    { const QSignalBlocker b(m_plBtn); m_plBtn->setChecked(m_plShown); }
    m_listBox->setVisible(m_plShown);
    setOnTop(s.value(QStringLiteral("mini/onTop"), false).toBool());
    applySize();
    if (s.contains(QStringLiteral("mini/pos"))) move(s.value(QStringLiteral("mini/pos")).toPoint());
}

void MiniPlayer::mousePressEvent(QMouseEvent *e)
{
    if (e->button() == Qt::LeftButton && windowHandle()) {
        windowHandle()->startSystemMove();
    }
}

void MiniPlayer::contextMenuEvent(QContextMenuEvent *e)
{
    if (m_list->isAncestorOf(childAt(e->pos()))) return;
    if (m_ctx) m_ctx->exec(e->globalPos());
}

void MiniPlayer::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls()) e->acceptProposedAction();
}

void MiniPlayer::dropEvent(QDropEvent *e)
{
    QStringList paths;
    for (const QUrl &u : e->mimeData()->urls())
        if (u.isLocalFile()) paths << u.toLocalFile();
    if (!paths.isEmpty()) emit filesDropped(paths);
}

void MiniPlayer::moveEvent(QMoveEvent *e)
{
    QWidget::moveEvent(e);
}

void MiniPlayer::resizeEvent(QResizeEvent *e)
{
    QWidget::resizeEvent(e);
    if (m_applying || !isVisible()) return;
    QSettings s;
    s.setValue(key("width"), width());
    if (m_plShown) s.setValue(key("height"), height());
}
