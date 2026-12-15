#pragma once
#include <QMainWindow>

class MainWindow : public QMainWindow
{
public:
    explicit MainWindow(QWidget *parent = nullptr);
    void importCsv(const QString &path);
private:
    class Chart;
    Chart *chart;
};
