#include "TTimeLineEntity.h"

#include "TTimeRef.h"
#include "TLocation.h"

TTimeRef TTimeLineEntity::get_location_start() const
{
    return m_location.get_start();
}

TTimeRef TTimeLineEntity::get_location_end() const
{
    return m_location.get_end();
}
