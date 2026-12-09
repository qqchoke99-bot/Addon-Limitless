#pragma once

class IClientInstance;

namespace tacz::client::settings {

void enable();
void disable();
bool isOpen();
void open(IClientInstance& client);

} // namespace tacz::client::settings
