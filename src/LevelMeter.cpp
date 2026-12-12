#include "LevelMeter.h"
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace {
constexpr int    kScaleW   = 30;
constexpr int    kTop      = 14;
constexpr int    kBottom   = 22;
constexpr int    kGap      = 3;
constexpr double kFallDbS  = 40.0;
constexpr double kHoldFall = 25.0;
constexpr qint64 kHoldMs   = 1500;
constexpr double kReleaseDbS = 400.0;     // fall speed after "release": ~0.25 s to empty
constexpr qint64 kOverHoldMs = 3000;      // overs (> 0 dB) stay visible longer

QColor ledColor(double loDb)
{
    if (loDb >= 0.0)   return QColor(235, 40, 30);     // over 0 dB: red
    if (loDb >= -6.0)  return QColor(255, 140, 0);     // orange
    if (loDb >= -18.0) return QColor(240, 215, 0);     // yellow
    return QColor(0, 205, 70);                          // green
}
}

LevelMeter::LevelMeter(QWidget *parent) : QWidget(parent)
{
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
    setChannels(2);
    m_clock.start();
    connect(&m_timer, &QTimer::timeout, this, &LevelMeter::tick);
    m_timer.start(30);
}

void LevelMeter::setConfig(const MeterConfig &c)
{
    m_cfg = c;
    m_cfg.sanitize();
    setChannels(int(m_disp.size()));
    update();
}

void LevelMeter::setChannels(int n)
{
    n = std::max(1, n);
    m_disp.fill(m_cfg.minDb, n);
    m_hold.fill(m_cfg.minDb, n);
    m_holdAt.fill(0, n);
    m_vuTarget.fill(-30.0, n);
    m_needle.fill(-30.0, n);
    updateGeometry();
}

int LevelMeter::scaleWidth() const { return m_cfg.showScale ? kScaleW : 0; }

// LED k spans [bottom + k*step, bottom + (k+1)*step). The grid is anchored at 0 dB, so there is
// always a LED whose lower edge is exactly 0 dB - that LED (and everything above) is red.
int LevelMeter::topIndex() const
{
    return std::max(1, int(std::ceil(m_cfg.maxDb / m_cfg.ledStepDb - 1e-9)));
}

double LevelMeter::gridTop() const { return topIndex() * m_cfg.ledStepDb; }

int LevelMeter::ledCount() const
{
    return std::max(1, int(std::ceil((gridTop() - m_cfg.minDb) / m_cfg.ledStepDb - 1e-9)));
}

double LevelMeter::gridBottom() const { return (topIndex() - ledCount()) * m_cfg.ledStepDb; }

void LevelMeter::setHorizontal(bool on)
{
    m_horizontal = on;
    setSizePolicy(on ? QSizePolicy::Expanding : QSizePolicy::Fixed, on ? QSizePolicy::Fixed : QSizePolicy::Expanding);
    updateGeometry();
    update();
}

double LevelMeter::peakHoldDb() const
{
    double m = m_cfg.minDb;
    for (double v : m_hold) m = std::max(m, v);
    return m;
}

QSize LevelMeter::sizeHint() const
{
    if (m_horizontal) return QSize(300, 120);
    return QSize(scaleWidth() + int(m_disp.size()) * (m_cfg.barWidth + kGap) + 6, 260);
}

QSize LevelMeter::minimumSizeHint() const
{
    if (m_horizontal) return QSize(200, sizeHint().height());
    return QSize(sizeHint().width(), 240);     // keeps the (many, thin) LEDs readable
}

void LevelMeter::setLevels(const QVector<double> &peak, const QVector<double> &rms)
{
    if (peak.isEmpty()) return;
    m_released = false;                 // new data: normal behaviour again
    if (peak.size() != m_disp.size()) setChannels(int(peak.size()));
    const qint64 now = m_clock.elapsed();
    for (int i = 0; i < peak.size(); ++i) {
        const double pk = std::isnan(peak[i]) ? m_cfg.minDb : std::clamp(peak[i], m_cfg.minDb, gridTop());
        m_disp[i] = std::max(m_disp[i], pk);
        if (pk >= m_hold[i]) { m_hold[i] = pk; m_holdAt[i] = now; }
        // analogue VU target (Aurora card): RMS, 0 VU = -14 dBFS
        const double r = i < rms.size() && !std::isnan(rms[i]) ? rms[i] : m_cfg.minDb;
        m_vuTarget[i] = r + 14.0;
    }
}

void LevelMeter::release()
{
    m_released = true;
}

void LevelMeter::reset()
{
    m_released = false;
    setChannels(int(m_disp.size()));
    update();
}

void LevelMeter::tick()
{
    const qint64 now = m_clock.elapsed();
    double dt = (now - m_last) / 1000.0;
    m_last = now;
    if (dt <= 0 || dt > 1) dt = 0.03;
    for (int i = 0; i < m_disp.size(); ++i) {
        m_disp[i] = std::max(m_cfg.minDb, m_disp[i] - (m_released ? kReleaseDbS : kFallDbS) * dt);
        if (m_released || now - m_holdAt[i] > (m_hold[i] > 0.0 ? kOverHoldMs : kHoldMs))
            m_hold[i] = std::max(m_cfg.minDb, m_hold[i] - (m_released ? kReleaseDbS : kHoldFall) * dt);
        m_hold[i] = std::max(m_hold[i], m_disp[i]);
        m_vuTarget[i] = m_released ? -30.0 : std::max(-30.0, m_vuTarget[i] - kFallDbS * dt * 0.5);   // no data: drift back
        // VU ballistics: ~300 ms to reach the target
        m_needle[i] += (m_vuTarget[i] - m_needle[i]) * std::min(1.0, dt / 0.3 * 2.2);
    }
    update();
}

void LevelMeter::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    if (m_horizontal) { paintHorizontal(p); return; }
    p.fillRect(rect(), palette().color(QPalette::Window));

    const int n = int(m_disp.size());
    const int sw = scaleWidth();
    const QRect plot(sw, kTop, width() - sw - 4, height() - kTop - kBottom);
    if (plot.height() < 20 || plot.width() < n * 3) return;

    const double top = gridTop(), bot = gridBottom();
    const double range = top - bot;
    const int nLeds = ledCount();
    const double ledH = double(plot.height()) / nLeds;
    auto yOf = [&](double db) {
        db = std::clamp(db, bot, top);
        return plot.top() + int(std::lround((top - db) / range * plot.height()));
    };

    QFont f = font();
    f.setPointSizeF(std::max(6.0, f.pointSizeF() - 2.0));
    p.setFont(f);
    const QColor txt = palette().color(QPalette::WindowText);
    QColor grid = txt; grid.setAlpha(60);

    // ---- dB scale (0 dB gets priority, top value sits above its tick, close labels are skipped)
    if (m_cfg.showScale) {
        static const int ticks[] = {0, -6, -12, -24, -36, -48, -60, -75, -90, -105, -120};
        QVector<int> usedY;
        auto drawLabel = [&](int db, int y, bool above) {
            const QString s = db > 0 ? QStringLiteral("+%1").arg(db) : QString::number(db);
            p.setPen(grid);
            p.drawLine(plot.left() - 3, y, plot.left() - 1, y);
            p.setPen(txt);
            if (above) p.drawText(QRect(0, y - 13, sw - 5, 12), Qt::AlignRight | Qt::AlignBottom, s);
            else       p.drawText(QRect(0, y - 6, sw - 5, 12), Qt::AlignRight | Qt::AlignVCenter, s);
        };
        for (int db : ticks) {
            if (db > top || db < m_cfg.minDb) continue;
            const int y = yOf(db);
            bool clash = false;
            for (int u : usedY) clash = clash || std::abs(u - y) < 11;
            if (clash) continue;
            usedY.append(y);
            drawLabel(db, y, false);
        }
        const int topDb = int(std::lround(top));
        if (topDb > 0) drawLabel(topDb, plot.top(), true);
    }

    // ---- LED ladders
    p.setRenderHint(QPainter::Antialiasing);
    p.setPen(Qt::NoPen);
    const int slot = m_cfg.barWidth + kGap;
    // thin LEDs get a thinner gap so that 124 of them still fit and look like a ladder
    const double gap = ledH >= 4.0 ? 1.0 : (ledH >= 2.5 ? 0.6 : 0.0);
    const double radius = std::min(1.5, std::max(0.0, (ledH - gap) / 2.0));
    for (int i = 0; i < n; ++i) {
        const int x0 = plot.left() + i * slot;
        const int holdLed = m_hold[i] > m_cfg.minDb + 0.5
            ? std::clamp(int((m_hold[i] - bot) / m_cfg.ledStepDb), 0, nLeds - 1) : -1;

        for (int j = 0; j < nLeds; ++j) {
            const double lo = (j + topIndex() - nLeds) * m_cfg.ledStepDb;   // integer index * step: LED at 0 dB is exactly 0.0
            const QColor c = ledColor(lo);
            const bool lit = m_disp[i] > std::max(lo, m_cfg.minDb) + 1e-6;
            const double yBottom = plot.bottom() + 1 - j * ledH;
            const QRectF r(x0, yBottom - ledH + gap, m_cfg.barWidth, std::max(1.0, ledH - gap));

            if (lit)               p.setBrush(c);
            else if (j == holdLed) p.setBrush(c.lighter(115));   // peak-hold LED
            else                   p.setBrush(c.darker(500));    // unlit LED
            p.drawRoundedRect(r, radius, radius);
        }

        const QString label = n == 1 ? QStringLiteral("M")
                            : n == 2 ? (i == 0 ? QStringLiteral("L") : QStringLiteral("R"))
                                     : QString::number(i + 1);
        p.setPen(txt);
        p.drawText(QRect(x0 - 2, plot.bottom() + 4, m_cfg.barWidth + 4, 14), Qt::AlignCenter, label);
        p.setPen(Qt::NoPen);
    }
}

// Horizontal Aurora variant: a pair of retro analogue VU meters (one needle per channel) on a
// cream dial. The needle follows the RMS level with VU-like ballistics (~300 ms); 0 VU = -14 dBFS.
// A small red lamp lights while the peak-hold level is above 0 dBFS.
void LevelMeter::paintHorizontal(QPainter &p)
{
    p.setRenderHint(QPainter::Antialiasing);
    const int n = std::min(2, int(m_needle.size()));
    const double gapX = 10;
    const double w = (width() - gapX * (n - 1)) / n, h = height() - 2;
    constexpr double vuMin = -20.0, vuMax = 3.0, span = 34.0 * M_PI / 180.0;   // +-34 degrees
    auto pos = [&](double vu) {                    // classic VU scale is linear in voltage
        const double a = std::pow(10.0, vuMin / 20.0), b = std::pow(10.0, vuMax / 20.0);
        return (std::pow(10.0, std::clamp(vu, vuMin, vuMax) / 20.0) - a) / (b - a);
    };
    QFont f = font();
    f.setPointSizeF(std::max(6.0, f.pointSizeF() - 2.5));
    // colours follow the active theme's palette (Aurora light / dark, Sonora, system)
    auto mix = [](const QColor &x, const QColor &y, double t) {
        return QColor::fromRgbF(x.redF() + (y.redF() - x.redF()) * t, x.greenF() + (y.greenF() - x.greenF()) * t,
                                x.blueF() + (y.blueF() - x.blueF()) * t);
    };
    const QPalette &pal = palette();
    const QColor base = pal.color(QPalette::Base), ink = pal.color(QPalette::WindowText);
    const QColor accent = pal.color(QPalette::Highlight);
    const bool dark = base.lightnessF() < 0.5;
    const QColor face = mix(base, accent, dark ? 0.10 : 0.06);
    const QColor rim = mix(face, ink, 0.35);
    const QColor red = dark ? QColor(240, 80, 65) : QColor(200, 45, 35);
    const QColor needle = dark ? mix(ink, accent, 0.25) : ink.darker(120);

    for (int i = 0; i < n; ++i) {
        const QRectF box(i * (w + gapX), 1, w, h);
        p.setPen(QPen(rim, 1.2));
        p.setBrush(face);
        p.drawRoundedRect(box, 6, 6);
        const QPointF pivot(box.center().x(), box.bottom() + box.height() * 0.15);
        const double R = pivot.y() - (box.top() + box.height() * 0.36);   // radius of the scale arc
        auto pt = [&](double t, double r) {
            const double ang = -span + 2 * span * t;
            return QPointF(pivot.x() + r * std::sin(ang), pivot.y() - r * std::cos(ang));
        };
        p.save();
        p.setClipRect(box.adjusted(2, 2, -2, -2));
        // scale arc: black, red from 0 VU up
        const double arcR = R;
        auto arc = [&](double t0, double t1, const QColor &c, double wdt) {
            QPainterPath path;
            const int steps = 24;
            for (int k = 0; k <= steps; ++k) {
                const QPointF q = pt(t0 + (t1 - t0) * k / steps, arcR);
                k ? path.lineTo(q) : path.moveTo(q);
            }
            p.setPen(QPen(c, wdt, Qt::SolidLine, Qt::FlatCap));
            p.setBrush(Qt::NoBrush);
            p.drawPath(path);
        };
        arc(0.0, pos(0.0), ink, 1.2);
        arc(pos(0.0), 1.0, red, 3.0);
        p.setFont(f);
        for (double vu : {-20.0, -10.0, -7.0, -5.0, -3.0, -2.0, -1.0, 0.0, 1.0, 2.0, 3.0}) {
            const double t = pos(vu);
            const bool major = vu == -20 || vu == -10 || vu == -5 || vu == -3 || vu == 0 || vu == 3;
            p.setPen(QPen(vu > 0 ? red : ink, major ? 1.4 : 1.0));
            p.drawLine(pt(t, arcR), pt(t, arcR + (major ? 7 : 4)));
            if (major) {
                const QPointF c = pt(t, arcR + 13);
                p.setPen(vu > 0 ? red : ink);
                const QString s = vu > 0 ? QStringLiteral("+%1").arg(int(vu)) : QString::number(int(vu));
                p.drawText(QRectF(c.x() - 14, c.y() - 7, 28, 14), Qt::AlignCenter, s);
            }
        }
        p.setPen(ink);
        QFont fb = f; fb.setBold(true); fb.setPointSizeF(f.pointSizeF() + 2);
        p.setFont(fb);
        p.drawText(QRectF(box.left(), box.top() + box.height() * 0.58, box.width(), 18), Qt::AlignCenter, QStringLiteral("VU"));
        p.setFont(f);
        const QString label = n == 1 ? QStringLiteral("M") : (i == 0 ? QStringLiteral("L") : QStringLiteral("R"));
        p.drawText(QRectF(box.left() + 8, box.bottom() - 18, 20, 14), Qt::AlignLeft | Qt::AlignVCenter, label);
        // peak lamp
        const bool over = m_hold[i] > 0.0;
        p.setPen(QPen(rim, 0.8));
        p.setBrush(over ? QColor(255, 50, 30) : mix(face, red, 0.35));
        p.drawEllipse(QPointF(box.right() - 14, box.bottom() - 11), 4, 4);
        // needle
        const double t = pos(m_needle[i]);
        p.setPen(QPen(needle, 1.6, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(pt(t, R * 0.30), pt(t, R + 9));
        p.restore();
        // pivot cover
        p.setPen(Qt::NoPen);
        p.setBrush(rim);
        p.drawRoundedRect(QRectF(box.center().x() - 18, box.bottom() - 7, 36, 6), 3, 3);
    }
}
