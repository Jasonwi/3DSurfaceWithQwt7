#include "MainWindow.h"
#include <QtWidgets>
#include "qwt_colormap_preset.h"
#include <algorithm>
#include <cmath>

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

struct SurfaceSample {
    double height;
    double gain;
};

template<class ColorAt>
static void drawTriangle(QImage &image, QPointF a, QPointF b, QPointF c,
                         SurfaceSample sa, SurfaceSample sb, SurfaceSample sc, const ColorAt &colorAt)
{
    const QPointF ab=b-a, ac=c-a;
    const double det=ab.x()*ac.y()-ab.y()*ac.x();
    if(std::abs(det)<1e-9) return;
    const QRect bounds=QPolygonF({a,b,c}).boundingRect().toAlignedRect().intersected(image.rect());
    for(int y=bounds.top(); y<=bounds.bottom(); ++y){
        auto *row=reinterpret_cast<QRgb *>(image.scanLine(y));
        for(int x=bounds.left(); x<=bounds.right(); ++x){
            const QPointF d=QPointF(x+.5,y+.5)-a;
            const double v=(d.x()*ac.y()-d.y()*ac.x())/det;
            const double w=(ab.x()*d.y()-ab.y()*d.x())/det;
            const double u=1-v-w;
            if(std::min({u,v,w}) < -1e-8) continue;
            row[x]=colorAt(u*sa.height+v*sb.height+w*sc.height,
                           u*sa.gain+v*sb.gain+w*sc.gain);
        }
    }
}

class MainWindow::Chart : public QWidget {
public:
    Grid data = gaussian();
    bool frame = true, grid = true, lighting = true;
    int map = 0, style = 3, theme = 0, legend = 1, strength = 35, azimuth = 135;
    double angle = 0.72, elevation = 0.47;
    QPoint last;
    void mousePressEvent(QMouseEvent *e) override { last = e->pos(); }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (!(e->buttons() & Qt::LeftButton)) return;
        QPoint delta = e->pos()-last;
        last = e->pos();
        angle += delta.x()*0.008;
        elevation = std::remainder(elevation+delta.y()*0.006, 2*qAcos(-1.0));
        update();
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
        const auto palette=QwtColorMapPreset::create(QwtColorMapPreset::availablePresets().at(map));
        const auto colorAt=[&](double t){return QColor::fromRgb(palette->rgb(0,1,t));};
        int cols=data.x.size(), rows=data.y.size();
        const double phi = qDegreesToRadians(double(azimuth));
        const QVector3D light(std::cos(phi)*.7071, std::sin(phi)*.7071, .7071);
        // Apply exposure in linear light. A horizontal patch keeps its palette color.
        const auto lightGain = [&](QVector3D normal) {
            const double diffuse = std::max(0.0f, QVector3D::dotProduct(normal, light));
            return 1.0 + (strength / 100.0) * (diffuse - light.z());
        };
        const auto litColor = [](QColor base, double gain) {
            const auto channel = [gain](double srgb) {
                const double linear = srgb <= 0.04045 ? srgb / 12.92
                    : std::pow((srgb + 0.055) / 1.055, 2.4);
                const double exposed = std::clamp(linear * gain, 0.0, 1.0);
                return exposed <= 0.0031308 ? 12.92 * exposed
                    : 1.055 * std::pow(exposed, 1.0 / 2.4) - 0.055;
            };
            return QColor::fromRgbF(channel(base.redF()), channel(base.greenF()), channel(base.blueF()));
        };
        QImage layer;
        QVector<SurfaceSample> samples;
        const auto pixelColor = [&](double height,double gain) {
            const auto base=colorAt(std::clamp(height,0.0,1.0));
            return lighting && strength ? litColor(base,gain).rgb() : base.rgb();
        };
        const double pixelRatio=devicePixelRatioF();
        if(style==3){
            layer=QImage((QSizeF(size())*pixelRatio).toSize(),QImage::Format_ARGB32_Premultiplied);
            layer.fill(Qt::transparent);
            samples.reserve(data.z.size());
            for(int j=0;j<rows;++j) for(int i=0;i<cols;++i){
                SurfaceSample sample{hi==lo?.5:(data.z[j*cols+i]-lo)/(hi-lo),1.0};
                if(lighting && hi>lo){
                    const int l=std::max(0,i-1), r=std::min(cols-1,i+1);
                    const int t=std::max(0,j-1), b=std::min(rows-1,j+1);
                    const double dx=(data.z[j*cols+r]-data.z[j*cols+l])/(hi-lo)*
                        (data.x.back()-data.x.front())/(data.x[r]-data.x[l]);
                    const double dy=(data.z[b*cols+i]-data.z[t*cols+i])/(hi-lo)*
                        (data.y.back()-data.y.front())/(data.y[b]-data.y[t]);
                    const auto normal=QVector3D(-.85*dx,-.85*dy,1).normalized();
                    sample.gain=lightGain(normal);
                }
                samples.append(sample);
            }
        }
        for(int j=0;j<rows-1;++j) for(int i=0;i<cols-1;++i){
            int a=nx?i:cols-2-i, b=ny?j:rows-2-j;
            QPolygonF face;
            double sum=0;
            for(QPoint offset : {QPoint(0,0),QPoint(1,0),QPoint(1,1),QPoint(0,1)}){
                int ix=a+offset.x(), iy=b+offset.y();
                double z=hi==lo?.5:(data.z[iy*cols+ix]-lo)/(hi-lo);
                sum+=z;
                face << point((data.x[ix]-data.x.front())/(data.x.back()-data.x.front()),
                              (data.y[iy]-data.y.front())/(data.y.back()-data.y.front()),z);
            }
            if(style==3){
                const int k=b*cols+a;
                for(auto &pt:face) pt*=pixelRatio;
                drawTriangle(layer,face[0],face[1],face[2],samples[k],samples[k+1],samples[k+cols+1],pixelColor);
                drawTriangle(layer,face[0],face[2],face[3],samples[k],samples[k+cols+1],samples[k+cols],pixelColor);
                continue;
            }
            QColor fill=colorAt(sum/4);
            if(lighting && hi > lo && style != 2){
                const double dx=(data.x[a+1]-data.x[a])/(data.x.back()-data.x.front());
                const double dy=(data.y[b+1]-data.y[b])/(data.y.back()-data.y.front());
                const int k=b*cols+a;
                const double slopeX=(data.z[k+1]-data.z[k]+data.z[k+cols+1]-data.z[k+cols])*.425/((hi-lo)*dx);
                const double slopeY=(data.z[k+cols]-data.z[k]+data.z[k+cols+1]-data.z[k+1])*.425/((hi-lo)*dy);
                const QVector3D normal=QVector3D(-slopeX,-slopeY,1).normalized();
                fill=litColor(fill,lightGain(normal));
            }
            p.setBrush(style==2 ? QBrush(Qt::NoBrush) : QBrush(fill));
            p.setPen(QPen(style==1 ? QColor(40,55,60,160) : fill,style==2?1:.7));
            p.drawPolygon(face);
        }
        if(style==3){layer.setDevicePixelRatio(pixelRatio);p.drawImage(QPointF(),layer);}
        p.setPen(QPen(QColor("#83939b"),1));
        if(frame) for(int i=0;i<2;++i) for(int j=0;j<2;++j){
            line(i,j,0,i,j,1); line(i,0,j,i,1,j); line(0,i,j,1,i,j);
        }
        p.setPen(ink);
        line(0,ny,0,1,ny,0); line(nx,0,0,nx,1,0);
        double zx=c>=0?0:1, zy=s>=0?1:0;
        line(zx,zy,0,zx,zy,1);
        auto tick=[&](QPointF pt,double value,int dx,int dy){
            p.drawLine(pt,pt+QPointF(dx*.1,dy*.25));
            p.drawText(QRectF(pt.x()+dx-32,pt.y()+dy-9,64,18),Qt::AlignCenter,QString::number(value,'g',5));
        };
        for(int i=0;i<=4;++i){
            double t=i*.25;
            tick(point(t,ny,0),data.x.front()+t*(data.x.back()-data.x.front()),s>=0?-12:12,15);
            if(t!=ny) tick(point(nx,t,0),data.y.front()+t*(data.y.back()-data.y.front()),s>=0?12:-12,15);
            tick(point(zx,zy,t),lo+t*(hi-lo),-29,0);
        }
        p.drawText(point(.5,ny,0)+QPointF(0,39),"X");
        p.drawText(point(nx,.5,0)+QPointF(0,39),"Y");
        p.drawText(point(zx,zy,1)+QPointF(-9,-15),"Z");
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
        for(int i=0;i<=2;++i){
            const double t=i*.5;
            QString label=QString::number(lo+t*(hi-lo),'g',5);
            if(vertical)
                p.drawText(QRectF(origin.x()+15,origin.y()+(1-t)*(length-1)-10,65,20),Qt::AlignVCenter,label);
            else
                p.drawText(QRectF(origin.x()+t*(length-1)-38,origin.y()+13,76,20),Qt::AlignCenter,label);
        }
    }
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
    connect(reset,&QPushButton::clicked,this,[this]{chart->data=gaussian();chart->update();});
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
    auto *style=choice("样式",{"平面着色 (flat)","填充＋网格","线框","插值着色 (interp)"},&Chart::style);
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
        bool enabled=light->isEnabled() && light->isChecked();
        intensity->setEnabled(enabled);direction->setEnabled(enabled);
    };
    connect(light,&QCheckBox::toggled,this,syncLighting);
    connect(style,QOverload<int>::of(&QComboBox::currentIndexChanged),this,syncLighting);
    v->addStretch();v->addWidget(new QLabel("拖动曲面可旋转视角"));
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
    chart->data=std::move(g);chart->update();
}
