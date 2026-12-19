#include "MainWindow.h"
#include <QtWidgets>
#include "qwt_colormap_preset.h"
#include <algorithm>
#include <cmath>
#include <memory>

struct Grid {
    QVector<double> x, y, z;
    QString title;
};

static Grid gaussian()
{
    Grid g;
    g.title = QStringLiteral("高斯曲面");
    for (int i = 0; i <= 50; ++i)
        g.x.append(-3.0 + 6.0 * i / 50);
    g.y = g.x;
    for (double y : g.y)
        for (double x : g.x)
            g.z.append(2 * std::exp(-(x*x + y*y)/4));
    return g;
}

struct TickSet {
    QVector<double> values;
    double step = 1.0;
};

// Pick a "nice" tick step (1, 2, 2.5, 4 or 5 times a power of ten) close to range/intervals.
static double niceTickStep(double range, int intervals)
{
    if(!(range>0) || !std::isfinite(range)) return 1.0;
    const double raw = range / std::max(1, intervals);
    const double magnitude = std::pow(10.0, std::floor(std::log10(raw)));
    const double normalized = raw / magnitude;
    static const double mantissas[] = {1.0, 2.0, 2.5, 4.0, 5.0, 10.0};
    double best = 10.0, bestDistance = 1e30;
    for(double m : mantissas){
        const double distance = std::abs(m - normalized);
        if(distance < bestDistance){
            bestDistance = distance;
            best = m;
        }
    }
    return best * magnitude;
}

static TickSet makeTicks(double lo, double hi, int intervals = 5)
{
    TickSet ticks;
    if(!(hi>lo) || !std::isfinite(lo) || !std::isfinite(hi)){
        ticks.values.append(lo);
        return ticks;
    }
    ticks.step = niceTickStep(hi - lo, intervals);
    const double eps = ticks.step * 1e-6;
    const double first = std::ceil((lo - eps) / ticks.step) * ticks.step;
    for(int i = 0; i < 1000; ++i){
        double value = first + i * ticks.step;
        if(value > hi + eps) break;
        if(std::abs(value) < eps) value = 0;
        ticks.values.append(value);
    }
    if(ticks.values.size() < 2){
        ticks.values.clear();
        ticks.values << lo << hi;
        ticks.step = hi - lo;
    }
    return ticks;
}

static int tickDecimals(double step)
{
    for(int d = 0; d <= 8; ++d){
        const double scaled = step * std::pow(10.0, d);
        if(std::abs(scaled - std::round(scaled)) < 1e-6 * std::max(1.0, std::abs(scaled)))
            return d;
    }
    return 6;
}

static QString formatTick(double value, double step)
{
    if(std::abs(value) < step * 1e-6) value = 0;
    const int decimals = tickDecimals(step);
    QString text = QString::number(value, 'f', decimals);
    if(decimals > 0 && text.contains('.')){
        while(text.endsWith('0')) text.chop(1);
        if(text.endsWith('.')) text.chop(1);
    }
    if(text == QStringLiteral("-0")) text = QStringLiteral("0");
    return text;
}

static QColor litColor(QColor base, double gain)
{
    const auto channel = [gain](double srgb) {
        const double linear = srgb <= 0.04045 ? srgb / 12.92
            : std::pow((srgb + 0.055) / 1.055, 2.4);
        const double exposed = std::clamp(linear * gain, 0.0, 1.0);
        return exposed <= 0.0031308 ? 12.92 * exposed
            : 1.055 * std::pow(exposed, 1.0 / 2.4) - 0.055;
    };
    return QColor::fromRgbF(channel(base.redF()), channel(base.greenF()), channel(base.blueF()));
}

static double lightGain(const QVector3D& normal, const QVector3D& light, double strength)
{
    const double diffuse = std::max(0.0f, QVector3D::dotProduct(normal, light));
    return 1.0 + (strength / 100.0) * (diffuse - light.z());
}

// Gouraud-style triangle fill: vertex colors are interpolated with barycentric
// weights and written as opaque pixels. No per-pixel color lookup or lighting.
static void rasterTriangle(QImage& image, QPointF a, QPointF b, QPointF c,
                           QRgb ca, QRgb cb, QRgb cc)
{
    const QPointF ab = b - a, ac = c - a;
    const double det = ab.x() * ac.y() - ab.y() * ac.x();
    if (std::abs(det) < 1e-9)
        return;
    const double invDet = 1.0 / det;

    const int minX = std::max(0, int(std::floor(std::min({a.x(), b.x(), c.x()}))));
    const int maxX = std::min(image.width() - 1, int(std::ceil(std::max({a.x(), b.x(), c.x()}))));
    const int minY = std::max(0, int(std::floor(std::min({a.y(), b.y(), c.y()}))));
    const int maxY = std::min(image.height() - 1, int(std::ceil(std::max({a.y(), b.y(), c.y()}))));
    if (minX > maxX || minY > maxY)
        return;

    // Barycentric weights: v for vertex b, w for vertex c, u = 1 - v - w for a.
    const double dvdx = ac.y() * invDet;
    const double dvdy = -ac.x() * invDet;
    const double dwdx = -ab.y() * invDet;
    const double dwdy = ab.x() * invDet;

    const double r0 = qRed(ca), g0 = qGreen(ca), b0 = qBlue(ca);
    const double dr1 = qRed(cb) - r0, dr2 = qRed(cc) - r0;
    const double dg1 = qGreen(cb) - g0, dg2 = qGreen(cc) - g0;
    const double db1 = qBlue(cb) - b0, db2 = qBlue(cc) - b0;

    const double eps = -1e-8;
    const double startY = minY + 0.5 - a.y();
    double vRow = ((minX + 0.5 - a.x()) * ac.y() - startY * ac.x()) * invDet;
    double wRow = (ab.x() * startY - ab.y() * (minX + 0.5 - a.x())) * invDet;
    for (int y = minY; y <= maxY; ++y) {
        QRgb* row = reinterpret_cast<QRgb*>(image.scanLine(y));
        double v = vRow, w = wRow;
        for (int x = minX; x <= maxX; ++x, v += dvdx, w += dwdx) {
            if (v < eps || w < eps || v + w > 1.0 + 1e-8)
                continue;
            const int r = qBound(0, int(r0 + v * dr1 + w * dr2 + 0.5), 255);
            const int g = qBound(0, int(g0 + v * dg1 + w * dg2 + 0.5), 255);
            const int bl = qBound(0, int(b0 + v * db1 + w * db2 + 0.5), 255);
            row[x] = 0xff000000u | (uint(r) << 16) | (uint(g) << 8) | uint(bl);
        }
        vRow += dvdy;
        wRow += dwdy;
    }
}

class MainWindow::Chart : public QWidget {
public:
    struct DataTip { double x = 0, y = 0, z = 0; };
    Grid data = gaussian();
    bool frame = true, grid = true, lighting = true, mesh = false;
    int map = 0, style = 3, theme = 0, legend = 1, strength = 35, azimuth = 135;
    double angle = 0.72, elevation = 0.47;
    QPoint last, pressPos;
    bool dragging = false;
    bool hasHover = false;
    DataTip hoverTip;
    QVector<DataTip> pinnedTips;
    std::function<void()> viewChanged;
    Chart() { setMouseTracking(true); }
    void setData(Grid g) { data = std::move(g); ++dataRevision; pinnedTips.clear(); hasHover = false; update(); }
    QString viewText() const {
        double horizontal=std::fmod(qRadiansToDegrees(angle),360.0);
        if(horizontal<0) horizontal+=360.0;
        const double vertical=std::remainder(qRadiansToDegrees(elevation),360.0);
        return QStringLiteral("水平角 %1°  仰角 %2°").arg(horizontal,0,'f',1).arg(vertical,0,'f',1);
    }
    void mousePressEvent(QMouseEvent *e) override {
        if (e->button() == Qt::RightButton) {
            if (!pinnedTips.isEmpty()) { pinnedTips.clear(); update(); }
            return;
        }
        if (e->button() == Qt::LeftButton) {
            last = e->pos();
            pressPos = e->pos();
            dragging = false;
        }
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (e->buttons() & Qt::LeftButton) {
            if (!dragging && (e->pos()-pressPos).manhattanLength() >= 3) dragging = true;
            if (!dragging) return;
            QPoint delta = e->pos()-last;
            last = e->pos();
            angle += delta.x()*0.008;
            elevation = std::remainder(elevation+delta.y()*0.006, 2*qAcos(-1.0));
            hasHover = false;
            update();
            if(viewChanged) viewChanged();
            return;
        }
        DataTip tip;
        hasHover = hitTest(QPointF(e->pos()), tip);
        if (hasHover) hoverTip = tip;
        update();
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if (e->button() != Qt::LeftButton) return;
        if (!dragging) {
            DataTip tip;
            if (hitTest(QPointF(e->pos()), tip)) pinnedTips.append(tip);
        }
        dragging = false;
        DataTip tip;
        hasHover = hitTest(QPointF(e->pos()), tip);
        if (hasHover) hoverTip = tip;
        update();
    }
    void leaveEvent(QEvent *e) override {
        Q_UNUSED(e);
        if (hasHover) { hasHover = false; update(); }
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this);
        const bool dark = theme == 1;
        const QColor ink(dark ? "#ecf1f5" : "#243744");
        p.fillRect(rect(),dark ? QColor("#192531") : Qt::white);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(ink);
        QFont titleFont = font(); titleFont.setPointSize(16); titleFont.setBold(true);
        p.setFont(titleFont);
        p.drawText(QRect(24,16,width()-48,38), Qt::AlignCenter,
                   p.fontMetrics().elidedText(data.title,Qt::ElideMiddle,width()-60));
        p.setFont(font());
        const auto limits = std::minmax_element(data.z.begin(), data.z.end());
        const double lo = *limits.first, hi = *limits.second;
        const TickSet xTicks=makeTicks(data.x.front(),data.x.back());
        const TickSet yTicks=makeTicks(data.y.front(),data.y.back());
        const TickSet zTicks=makeTicks(lo,hi);
        const double c = std::cos(angle), s = std::sin(angle);
        const double scale = std::min((width()-150)/1.5,(height()-150)/2.0);
        auto point = [&](double x,double y,double z) {
            x -= .5; y -= .5;
            return QPointF(width()*.47+scale*(c*x-s*y),
                height()*.51+scale*((s*x+c*y)*std::sin(elevation)-(z-.5)*.85*std::cos(elevation)));
        };
        double nx = s*std::cos(elevation)>=0, ny = c*std::cos(elevation)>=0;
        auto line = [&](double x,double y,double z,double a,double b,double h){
            p.drawLine(point(x,y,z),point(a,b,h));
        };
        p.setPen(QPen(QColor(dark ? "#455765" : "#d6dfe3"),1));
        for(int i=0;i<=4;++i){
            double t=i*.25;
            if(grid){
                line(t,0,0,t,1,0); line(0,t,0,1,t,0);
                line(1-nx,0,t,1-nx,1,t); line(0,1-ny,t,1,1-ny,t);
            }
        }
        const auto& pal = palette();
        const auto colorAt=[&](double t){return QColor::fromRgb(pal.rgb(0,1,t));};
        const int cols=data.x.size(), rows=data.y.size();
        const double xSpan = data.x.back() - data.x.front();
        const double ySpan = data.y.back() - data.y.front();
        // Normalized heights and projected screen points are shared by all styles.
        QVector<double> normZ(rows*cols);
        QVector<QPointF> projected(rows*cols);
        for(int j=0;j<rows;++j){
            const double ty = (data.y[j]-data.y.front())/ySpan;
            for(int i=0;i<cols;++i){
                const int k=j*cols+i;
                const double tz = hi==lo ? .5 : (data.z[k]-lo)/(hi-lo);
                normZ[k]=tz;
                projected[k]=point((data.x[i]-data.x.front())/xSpan,ty,tz);
            }
        }
        const double phi = qDegreesToRadians(double(azimuth));
        const QVector3D light(std::cos(phi)*.7071, std::sin(phi)*.7071, .7071);
        const bool drawMesh = mesh && style != 2;
        const QColor meshPen(40,55,60,160);
        const double pixelRatio=devicePixelRatioF();
        if(style==3){
            ensureVertexColors(lo, hi);
            const QSize target=(QSizeF(size())*pixelRatio).toSize();
            if(m_layer.size()!=target)
                m_layer=QImage(target,QImage::Format_ARGB32_Premultiplied);
            m_layer.fill(Qt::transparent);
            for(int j=0;j<rows-1;++j) for(int i=0;i<cols-1;++i){
                int a=nx?i:cols-2-i, b=ny?j:rows-2-j;
                const int k=b*cols+a;
                const QPointF p0=projected[k]*pixelRatio;
                const QPointF p1=projected[k+1]*pixelRatio;
                const QPointF p2=projected[k+cols+1]*pixelRatio;
                const QPointF p3=projected[k+cols]*pixelRatio;
                rasterTriangle(m_layer,p0,p1,p2,
                               m_vertexColors[k],m_vertexColors[k+1],m_vertexColors[k+cols+1]);
                rasterTriangle(m_layer,p0,p2,p3,
                               m_vertexColors[k],m_vertexColors[k+cols+1],m_vertexColors[k+cols]);
            }
        } else {
            for(int j=0;j<rows-1;++j) for(int i=0;i<cols-1;++i){
                int a=nx?i:cols-2-i, b=ny?j:rows-2-j;
                const int k=b*cols+a;
                const QPolygonF face({projected[k],projected[k+1],projected[k+cols+1],projected[k+cols]});
                QColor fill=colorAt((normZ[k]+normZ[k+1]+normZ[k+cols+1]+normZ[k+cols])*.25);
                if(lighting && hi > lo && style != 2){
                    const double dx=(data.x[a+1]-data.x[a])/xSpan;
                    const double dy=(data.y[b+1]-data.y[b])/ySpan;
                    const double slopeX=(data.z[k+1]-data.z[k]+data.z[k+cols+1]-data.z[k+cols])*.425/((hi-lo)*dx);
                    const double slopeY=(data.z[k+cols]-data.z[k]+data.z[k+cols+1]-data.z[k+1])*.425/((hi-lo)*dy);
                    const QVector3D normal=QVector3D(-slopeX,-slopeY,1).normalized();
                    fill=litColor(fill,lightGain(normal,light,strength));
                }
                p.setBrush(style==2 ? QBrush(Qt::NoBrush) : QBrush(fill));
                p.setPen(QPen(drawMesh ? meshPen : fill, drawMesh ? 1.0 : (style==2 ? 1.0 : .7)));
                p.drawPolygon(face);
            }
        }
        if(style==3){
            m_layer.setDevicePixelRatio(pixelRatio);
            p.drawImage(QPointF(),m_layer);
            if(mesh){
                p.save();
                p.setPen(QPen(meshPen,1));
                QPolygonF poly;
                for(int j=0;j<rows;++j){
                    poly.clear(); poly.reserve(cols);
                    for(int i=0;i<cols;++i) poly << projected[j*cols+i];
                    p.drawPolyline(poly);
                }
                for(int i=0;i<cols;++i){
                    poly.clear(); poly.reserve(rows);
                    for(int j=0;j<rows;++j) poly << projected[j*cols+i];
                    p.drawPolyline(poly);
                }
                p.restore();
            }
        }
        p.setPen(QPen(QColor("#83939b"),1));
        if(frame) for(int i=0;i<2;++i) for(int j=0;j<2;++j){
            line(i,j,0,i,j,1); line(i,0,j,i,1,j); line(0,i,j,1,i,j);
        }
        p.setPen(ink);
        double zx=c>=0?0:1, zy=s>=0?1:0;
        const QPointF z0=point(zx,zy,0), z1=point(zx,zy,1);
        const QPointF center=point(.5,.5,.5);
        const bool showZ=std::abs(z1.y()-z0.y())>=72.0;
        auto steepEdge=[&](QPointF d){
            const double len=std::hypot(d.x(),d.y());
            return len>1e-6 && std::abs(d.x())/len<0.4;
        };
        // A steep depth edge would run into the left-side Z axis labels. In that case
        // move it to the parallel bottom edge on the outer right side instead of hiding it.
        int xEdgeY=ny;
        QPointF x0=point(0,xEdgeY,0), x1=point(1,xEdgeY,0);
        if(steepEdge(x1-x0)){
            const int alt=1-xEdgeY;
            const QPointF a=point(0,alt,0), b=point(1,alt,0);
            if(((a+b)/2-center).x()>((x0+x1)/2-center).x()){ xEdgeY=alt; x0=a; x1=b; }
        }
        int yEdgeX=nx;
        QPointF y0=point(yEdgeX,0,0), y1=point(yEdgeX,1,0);
        if(steepEdge(y1-y0)){
            const int alt=1-yEdgeX;
            const QPointF a=point(alt,0,0), b=point(alt,1,0);
            if(((a+b)/2-center).x()>((y0+y1)/2-center).x()){ yEdgeX=alt; y0=a; y1=b; }
        }
        const bool showX=std::hypot(x1.x()-x0.x(),x1.y()-x0.y())>=40.0;
        const bool showY=std::hypot(y1.x()-y0.x(),y1.y()-y0.y())>=40.0;
        // Outward label direction: from the projected cube center through the edge midpoint.
        auto outward=[&](QPointF a,QPointF b){
            QPointF n=(a+b)/2-center;
            double len=std::hypot(n.x(),n.y());
            if(len<1e-9) return QPointF(0,1);
            return QPointF(n.x()/len,n.y()/len);
        };
        auto axisTicks=[&](QPointF a,QPointF b,double v0,double v1,const TickSet& ticks,QPointF n,const QString& name,double skipT){
            const double len=std::hypot(b.x()-a.x(),b.y()-a.y());
            if(len<1e-6) return;
            for(double value : ticks.values){
                const double t=(value-v0)/(v1-v0);
                if(t<-1e-6 || t>1.0+1e-6) continue;
                if(skipT>=0 && std::abs(t-skipT)<1e-4) continue;
                const QPointF pt=a+(b-a)*t;
                p.drawLine(pt,pt+n*4);
                const QPointF tp=pt+n*20;
                p.drawText(QRectF(tp.x()-32,tp.y()-9,64,18),Qt::AlignCenter,formatTick(value,ticks.step));
            }
            if(!name.isEmpty()){
                const QPointF mp=a+(b-a)*.5+n*44;
                p.drawText(QRectF(mp.x()-20,mp.y()-10,40,20),Qt::AlignCenter,name);
            }
        };
        if(showX){ p.drawLine(x0,x1); axisTicks(x0,x1,data.x.front(),data.x.back(),xTicks,outward(x0,x1),"X",-1); }
        if(showY){
            p.drawLine(y0,y1);
            // The front bottom corner is shared with X; draw that value only once.
            axisTicks(y0,y1,data.y.front(),data.y.back(),yTicks,outward(y0,y1),"Y",showX?xEdgeY:-1);
        }
        if(showZ){
            p.drawLine(z0,z1);
            axisTicks(z0,z1,lo,hi,zTicks,QPointF(-1,0),QString(),-1);
            p.drawText(z1+QPointF(-9,-15),"Z");
        }
        auto drawTip=[&](const DataTip& tip,bool pinned){
            const double tx=xSpan!=0?(tip.x-data.x.front())/xSpan:0.5;
            const double ty=ySpan!=0?(tip.y-data.y.front())/ySpan:0.5;
            const double tz=hi>lo?(tip.z-lo)/(hi-lo):0.5;
            const QPointF pt=point(tx,ty,tz);
            const QColor valueColor(92,189,255);
            const QColor boxBg(255,255,255,240);
            const QColor boxBorder(160,172,180);
            const QString labels[3]={QStringLiteral("X"),QStringLiteral("Y"),QStringLiteral("Z")};
            const QString values[3]={QString::number(tip.x,'g',6),QString::number(tip.y,'g',6),QString::number(tip.z,'g',6)};
            const QString separator=QStringLiteral("  ");
            const QFontMetrics fm(p.font());
            const int lineH=fm.height();
            int textW=0;
            const double prefixW[3]={double(fm.horizontalAdvance(labels[0]+separator)),double(fm.horizontalAdvance(labels[1]+separator)),double(fm.horizontalAdvance(labels[2]+separator))};
            for(int n=0;n<3;++n) textW=std::max(textW,fm.horizontalAdvance(labels[n]+separator+values[n]));
            const int padX=8, padY=5, boxW=textW+padX*2, boxH=lineH*3+padY*2;
            double bx=pt.x()+12, by=pt.y()+12;
            if(bx+boxW>width()-4) bx=pt.x()-12-boxW;
            if(by+boxH>height()-4) by=pt.y()-12-boxH;
            bx=std::clamp(bx,4.0,std::max(4.0,double(width())-4.0-boxW));
            by=std::clamp(by,4.0,std::max(4.0,double(height())-4.0-boxH));
            p.save();
            // Point marker: a white halo ring around a filled core, so the dot stays
            // legible on both dark and light surface colors.
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(255,255,255));
            p.drawEllipse(pt,6.0,6.0);
            p.setBrush(pinned?QColor(38,38,38):QColor(128,128,128));
            p.drawEllipse(pt,3.8,3.8);
            p.setBrush(boxBg);
            p.setPen(QPen(boxBorder,1));
            p.drawRoundedRect(QRectF(bx,by,boxW,boxH),3,3);
            int ty0=by+padY+fm.ascent();
            for(int n=0;n<3;++n){
                p.setPen(Qt::black);
                p.drawText(QPointF(bx+padX,ty0),labels[n]+separator);
                p.setPen(pinned?valueColor:QColor(Qt::black));
                p.drawText(QPointF(bx+padX+prefixW[n],ty0),values[n]);
                ty0+=lineH;
            }
            p.restore();
        };
        for(const DataTip& tip : pinnedTips) drawTip(tip,true);
        if(hasHover){
            bool same=false;
            for(const DataTip& tip : pinnedTips)
                if(std::abs(tip.x-hoverTip.x)<1e-9 && std::abs(tip.y-hoverTip.y)<1e-9 && std::abs(tip.z-hoverTip.z)<1e-9){ same=true; break; }
            if(!same) drawTip(hoverTip,false);
        }
        if (legend == 0) return;
        const bool vertical = legend == 1;
        const int length = vertical ? 144 : 180;
        const QPoint origin = vertical ? QPoint(width()-82,(height()-length)/2)
                                       : QPoint((width()-length)/2,height()-44);
        for(int k=0;k<length;++k){
            double t=double(k)/(length-1);
            p.setPen(colorAt(vertical ? 1-t : t));
            QPoint start=origin+(vertical ? QPoint(0,k) : QPoint(k,0));
            p.drawLine(start,start+(vertical ? QPoint(10,0) : QPoint(0,10)));
        }
        p.setPen(ink);
        for(double value : zTicks.values){
            const double t=hi>lo?(value-lo)/(hi-lo):0.0;
            const QString label=formatTick(value,zTicks.step);
            if(vertical)
                p.drawText(QRectF(origin.x()+15,origin.y()+(1-t)*(length-1)-10,65,20),Qt::AlignVCenter,label);
            else
                p.drawText(QRectF(origin.x()+t*(length-1)-38,origin.y()+13,76,20),Qt::AlignCenter,label);
        }
    }
private:
    // Find the frontmost surface point under a widget-space cursor position.
    bool hitTest(const QPointF& pos, DataTip& out) const
    {
        const int cols = data.x.size(), rows = data.y.size();
        if (cols < 2 || rows < 2 || data.z.size() < cols * rows)
            return false;
        const auto limits = std::minmax_element(data.z.begin(), data.z.end());
        const double lo = *limits.first, hi = *limits.second;
        const double xSpan = data.x.back() - data.x.front();
        const double ySpan = data.y.back() - data.y.front();
        const double c = std::cos(angle), s = std::sin(angle);
        const double se = std::sin(elevation), ce = std::cos(elevation);
        const double scale = std::min((width() - 150) / 1.5, (height() - 150) / 2.0);
        auto project = [&](double tx, double ty, double tz) {
            const double x = tx - .5, y = ty - .5;
            return QPointF(width() * .47 + scale * (c * x - s * y),
                height() * .51 + scale * ((s * x + c * y) * se - (tz - .5) * .85 * ce));
        };
        const int frontX = (s * ce >= 0) ? 1 : 0;
        const int frontY = (c * ce >= 0) ? 1 : 0;
        QVector<double> nxv(cols), nyv(rows), nzv(rows * cols);
        for (int i = 0; i < cols; ++i)
            nxv[i] = xSpan != 0 ? (data.x[i] - data.x.front()) / xSpan : 0.0;
        for (int j = 0; j < rows; ++j)
            nyv[j] = ySpan != 0 ? (data.y[j] - data.y.front()) / ySpan : 0.0;
        for (int k = 0; k < rows * cols; ++k)
            nzv[k] = hi == lo ? .5 : (data.z[k] - lo) / (hi - lo);
        auto projIndex = [&](int i, int j) { return project(nxv[i], nyv[j], nzv[j * cols + i]); };
        auto bary = [&](QPointF p, QPointF a, QPointF b, QPointF cc, double& u, double& v, double& w) {
            const QPointF ab = b - a, ac = cc - a;
            const double det = ab.x() * ac.y() - ab.y() * ac.x();
            if (std::abs(det) < 1e-12) return false;
            const QPointF d = p - a;
            v = (d.x() * ac.y() - d.y() * ac.x()) / det;
            w = (ab.x() * d.y() - ab.y() * d.x()) / det;
            u = 1 - v - w;
            return u >= -1e-6 && v >= -1e-6 && w >= -1e-6;
        };
        // Reverse paint order: the last drawn cell is the visible one on top.
        for (int jj = rows - 2; jj >= 0; --jj) for (int ii = cols - 2; ii >= 0; --ii) {
            const int a = frontX ? ii : cols - 2 - ii;
            const int b = frontY ? jj : rows - 2 - jj;
            const QPointF p0 = projIndex(a, b), p1 = projIndex(a + 1, b);
            const QPointF p2 = projIndex(a + 1, b + 1), p3 = projIndex(a, b + 1);
            double u, v, w;
            if (!bary(pos, p0, p2, p3, u, v, w) && !bary(pos, p0, p1, p2, u, v, w))
                continue;
            // Snap to the nearest original grid vertex of the hit cell: the data tip
            // must report the real sample, not an interpolated position.
            const QPointF corners[4] = {p0, p1, p2, p3};
            const int ci[4] = {a, a + 1, a + 1, a};
            const int cj[4] = {b, b, b + 1, b + 1};
            int nearest = 0;
            double bestDistance = 1e30;
            for (int n = 0; n < 4; ++n) {
                const QPointF d = corners[n] - pos;
                const double distance = d.x() * d.x() + d.y() * d.y();
                if (distance < bestDistance) { bestDistance = distance; nearest = n; }
            }
            out.x = data.x[ci[nearest]];
            out.y = data.y[cj[nearest]];
            out.z = data.z[cj[nearest] * cols + ci[nearest]];
            return true;
        }
        return false;
    }
    const QwtColorMap& palette()
    {
        if(!m_palette || m_paletteMap!=map){
            m_palette=QwtColorMapPreset::create(QwtColorMapPreset::availablePresets().at(map));
            m_paletteMap=map;
        }
        return *m_palette;
    }
    // Per-vertex lit colors only depend on data, colormap and light settings;
    // rotation does not touch them, so they are cached across frames.
    void ensureVertexColors(double lo, double hi)
    {
        const int cols=data.x.size(), rows=data.y.size();
        if(m_colorRevision==dataRevision && m_colorMap==map && m_colorLighting==lighting &&
           m_colorStrength==strength && m_colorAzimuth==azimuth &&
           m_vertexColors.size()==rows*cols)
            return;
        const auto& pal=palette();
        const double phi=qDegreesToRadians(double(azimuth));
        const QVector3D light(std::cos(phi)*.7071,std::sin(phi)*.7071,.7071);
        const bool useLight=lighting && strength!=0;
        m_vertexColors.resize(rows*cols);
        for(int j=0;j<rows;++j) for(int i=0;i<cols;++i){
            const double height=hi==lo?.5:(data.z[j*cols+i]-lo)/(hi-lo);
            QColor color=QColor::fromRgb(pal.rgb(0,1,std::clamp(height,0.0,1.0)));
            if(useLight && hi>lo){
                const int l=std::max(0,i-1), r=std::min(cols-1,i+1);
                const int t=std::max(0,j-1), b=std::min(rows-1,j+1);
                const double dx=(data.z[j*cols+r]-data.z[j*cols+l])/(hi-lo)*
                    (data.x.back()-data.x.front())/(data.x[r]-data.x[l]);
                const double dy=(data.z[b*cols+i]-data.z[t*cols+i])/(hi-lo)*
                    (data.y.back()-data.y.front())/(data.y[b]-data.y[t]);
                const QVector3D normal(-.85*dx,-.85*dy,1);
                color=litColor(color,lightGain(normal.normalized(),light,strength));
            }
            m_vertexColors[j*cols+i]=color.rgb();
        }
        m_colorRevision=dataRevision;
        m_colorMap=map;
        m_colorLighting=lighting;
        m_colorStrength=strength;
        m_colorAzimuth=azimuth;
    }

    std::unique_ptr<QwtColorMap> m_palette;
    int m_paletteMap=-1;
    QVector<QRgb> m_vertexColors;
    quint64 dataRevision=0;
    quint64 m_colorRevision=~quint64(0);
    int m_colorMap=-1, m_colorStrength=-1, m_colorAzimuth=-1;
    bool m_colorLighting=false;
    QImage m_layer;
};

MainWindow::MainWindow(QWidget *parent): QMainWindow(parent), chart(new Chart)
{
    setWindowTitle("三维曲面"); resize(1120,720); setMinimumSize(720,480);
    auto *root=new QWidget;
    auto *row=new QHBoxLayout(root); row->setContentsMargins(0,0,0,0); row->setSpacing(0);
    row->addWidget(chart,1);
    auto *panel=new QWidget;
    auto *v=new QVBoxLayout(panel); v->setContentsMargins(20,24,20,20); v->setSpacing(12);
    auto heading=[&](QString text){auto *l=new QLabel(text); QFont f=l->font();f.setBold(true);l->setFont(f);v->addWidget(l);};
    heading("数据源");
    auto *load=new QPushButton("导入 CSV…"); v->addWidget(load);
    connect(load,&QPushButton::clicked,this,[this]{
        auto path=QFileDialog::getOpenFileName(this,"导入坐标矩阵",{},"CSV (*.csv);;所有文件 (*)");
        if(!path.isEmpty()) importCsv(path);
    });
    auto *reset=new QPushButton("显示高斯曲面");v->addWidget(reset);
    connect(reset,&QPushButton::clicked,this,[this]{chart->setData(gaussian());});
    v->addSpacing(6);heading("外观");
    auto choice=[&](QString label,QStringList names,int Chart::*field){
        auto *box=new QComboBox;
        box->addItems(names);
        box->setCurrentIndex(chart->*field);
        auto *form=new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->addRow(label,box);v->addLayout(form);
        connect(box,QOverload<int>::of(&QComboBox::currentIndexChanged),this,[this,field](int i){
            chart->*field=i; chart->update();
        });
        return box;
    };
    choice("配色",QwtColorMapPreset::availablePresets(),&Chart::map);
    auto *style=choice("样式",{"平面着色 (flat)","填充","线框","插值着色 (interp)"},&Chart::style);
    auto *meshCheck=new QCheckBox("显示网格");
    meshCheck->setChecked(chart->mesh);
    v->addWidget(meshCheck);
    connect(meshCheck,&QCheckBox::toggled,this,[this](bool on){chart->mesh=on;chart->update();});
    choice("绘图主题",{"浅色","深色"},&Chart::theme);
    choice("色标",{"隐藏","右侧","底部"},&Chart::legend);
    heading("坐标");
    auto toggle=[&](QString text,bool Chart::*field){
        auto *cb=new QCheckBox(text);cb->setChecked(chart->*field);v->addWidget(cb);
        connect(cb,&QCheckBox::toggled,this,[this,field](bool on){chart->*field=on;chart->update();});
        return cb;
    };
    toggle("坐标外框",&Chart::frame);toggle("坐标网格",&Chart::grid);
    heading("光照");
    auto *light=toggle("启用漫反射",&Chart::lighting);
    auto slider=[&](QString label,int limit,int Chart::*field,QString suffix){
        auto *form=new QFormLayout;
        auto *spin=new QSpinBox;spin->setRange(0,limit);spin->setValue(chart->*field);spin->setSuffix(suffix);
        form->addRow(label,spin);v->addLayout(form);
        connect(spin,QOverload<int>::of(&QSpinBox::valueChanged),this,[this,field](int n){chart->*field=n;chart->update();});
        return spin;
    };
    auto *intensity=slider("强度",100,&Chart::strength,"%");
    auto *direction=slider("方位角",359,&Chart::azimuth,"°");
    auto syncLighting=[=]{
        light->setEnabled(style->currentIndex()!=2);
        meshCheck->setEnabled(style->currentIndex()!=2);
        bool enabled=light->isEnabled() && light->isChecked();
        intensity->setEnabled(enabled);direction->setEnabled(enabled);
    };
    connect(light,&QCheckBox::toggled,this,syncLighting);
    connect(style,QOverload<int>::of(&QComboBox::currentIndexChanged),this,syncLighting);
    syncLighting();
    v->addStretch();
    auto *hint=new QLabel("拖动旋转 · 悬停显示数值 · 单击固定数据提示 · 右键清除标注");
    hint->setWordWrap(true);
    v->addWidget(hint);
    auto *angleLabel=new QLabel(chart->viewText());
    v->addWidget(angleLabel);
    chart->viewChanged=[this,angleLabel]{ angleLabel->setText(chart->viewText()); };
    auto *scroll=new QScrollArea;
    scroll->setFrameShape(QFrame::NoFrame);scroll->setWidgetResizable(true);
    scroll->setFixedWidth(246);scroll->setWidget(panel);
    row->addWidget(scroll);setCentralWidget(root);
}

void MainWindow::importCsv(const QString &path)
{
    QFile file(path);
    auto fail=[&](QString reason){QMessageBox::warning(this,"导入失败",reason);};
    if(!file.open(QIODevice::ReadOnly|QIODevice::Text)){fail(file.errorString());return;}
    QTextStream in(&file);
    auto header=in.readLine().split(',');
    Grid g;g.title=QFileInfo(path).completeBaseName();
    auto append=[](QString text,QVector<double>& out){
        bool ok;double value=text.trimmed().toDouble(&ok);
        if(!ok || !std::isfinite(value))return false;
        out.append(value);return true;
    };
    for(int i=1;i<header.size();++i) if(!append(header[i],g.x)){fail("首行需要数值 X 坐标");return;}
    while(!in.atEnd()){
        QString line=in.readLine();if(line.trimmed().isEmpty())continue;
        auto cells=line.split(',');
        if(cells.size()!=header.size() || !append(cells[0],g.y)){fail("行宽或 Y 坐标无效");return;}
        for(int i=1;i<cells.size();++i) if(!append(cells[i],g.z)){fail("高度必须是有限数值");return;}
    }
    auto valid=[](const QVector<double>& axis){
        if(axis.size()<2)return false;
        for(int i=1;i<axis.size();++i)
            if(axis.front()<axis.back()?axis[i]<=axis[i-1]:axis[i]>=axis[i-1])return false;
        return true;
    };
    if(!valid(g.x)||!valid(g.y)){fail("X、Y 坐标各需至少两个点，并严格单调排列");return;}
    chart->setData(std::move(g));
}
