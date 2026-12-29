#include "dmi_audio.h"

bool dmi_mic_take(dmi_mic_lease_t *lease, dmi_mic_owner_t owner)
{
    int old = DMI_MIC_CLOSED;
    return (owner == DMI_MIC_LOCAL || owner == DMI_MIC_SESSION) &&
           atomic_compare_exchange_strong(&lease->current, &old, (int)owner);
}

bool dmi_mic_drop(dmi_mic_lease_t *lease, dmi_mic_owner_t owner)
{
    int old = owner;
    return (owner == DMI_MIC_LOCAL || owner == DMI_MIC_SESSION) &&
           atomic_compare_exchange_strong(&lease->current, &old, DMI_MIC_CLOSED);
}
