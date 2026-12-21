/**
 * @file receiver.cpp
 * @brief Registro de receptores.
 */
#include "vtvcore/receiver.h"

namespace vtv {

std::vector<ReceiverInfo>& ReceiverRegistry::storage()
{
    // Función con variable estática: evita el problema del orden de inicialización.
    static std::vector<ReceiverInfo> list;
    return list;
}

bool ReceiverRegistry::add(const ReceiverInfo& info)
{
    storage().push_back(info);
    return true;
}

const std::vector<ReceiverInfo>& ReceiverRegistry::list() { return storage(); }

} // namespace vtv
