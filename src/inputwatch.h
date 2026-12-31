#pragma once

#include <QQuickItem>
#include <QQuickWindow>

// Tells that somebody uses the window it is in. It sees every key and move of
// the mouse before the items do, and takes none.
class InputWatch : public QQuickItem {
    Q_OBJECT

public:
    using QQuickItem::QQuickItem;
    bool eventFilter(QObject *watched, QEvent *event) override;

signals:
    void used();

protected:
    void itemChange(ItemChange change, const ItemChangeData &data) override;

private:
    QPointer<QQuickWindow> m_window;
};
