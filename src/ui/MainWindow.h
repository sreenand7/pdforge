#pragma once

#include <QMainWindow>

class QAction;
class QLabel;

class MainWindow final : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);

private:
    void createActions();
    void createMenus();
    void createToolBar();
    void createCentralWidget();
    void createStatusArea();
    void showAboutDialog();

    QAction *openAction_ = nullptr;
    QAction *quitAction_ = nullptr;
    QAction *previousPageAction_ = nullptr;
    QAction *nextPageAction_ = nullptr;
    QAction *zoomInAction_ = nullptr;
    QAction *zoomOutAction_ = nullptr;
    QAction *fitPageAction_ = nullptr;
    QAction *fitWidthAction_ = nullptr;
    QAction *aboutAction_ = nullptr;
    QLabel *documentStatusLabel_ = nullptr;
};
