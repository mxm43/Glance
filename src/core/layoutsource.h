#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QVariantList>

namespace pv {

// What JustifiedLayout needs from a grid model. Implemented by the models
// shown in ThumbGrid; the layout reads everything through this interface and
// watches the model's row signals plus its aspectsChanged() signal.
class LayoutSource
{
public:
    virtual ~LayoutSource() = default;

    virtual int layoutCount() const = 0;
    // Width / height of the tile, or 0 while the size is still being read.
    // Files that cannot be read and folders report the default shape.
    virtual qreal layoutAspect(int row) const = 0;
    // Stable identity of a row (its path).
    virtual QString layoutKey(int row) const = 0;
    virtual int layoutRowOfKey(const QString &key) const = 0;
    // [{label, start, count, year, month}] when the model is grouped.
    virtual QVariantList layoutGroups() const = 0;
    // Rows whose sizes are needed now (replaces the previous request).
    virtual void requestAspects(const QList<int> &rows) = 0;
};

} // namespace pv

Q_DECLARE_INTERFACE(pv::LayoutSource, "pv.LayoutSource/1.0")
