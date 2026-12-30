#pragma once

#include "../app-state.h"

#include <QPointer>
#include <QVector>
#include <QWidget>

class QComboBox;
class QLabel;
class QTableWidget;

namespace tld {

class ActivityDock : public QWidget {
    Q_OBJECT
public:
    explicit ActivityDock(AppState *state, QWidget *parent = nullptr);

private slots:
    void applySnapshot();
    void onEvent(const tld::Event &event);
    void onFilterChanged();

private:
    static bool matchesFilter(const Event &event, int filterIndex);
    void rebuildTable();
    void insertRow(int row, const Event &event);
    void updateCount();

    QPointer<AppState> m_state;
    QComboBox *m_filter = nullptr;
    QLabel *m_count = nullptr;
    QTableWidget *m_table = nullptr;
    QVector<Event> m_events; // newest first, bounded to 200
};

} // namespace tld
