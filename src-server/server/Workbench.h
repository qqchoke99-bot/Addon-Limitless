#pragma once

#include <optional>

class Block;
class BlockPos;
class BlockSource;
class IConstBlockSource;
class ItemStack;

namespace tacz::server::workbench {

void enable();
void disable();
void reloadConfig();
void setTableFilterEnabled(bool enabled, bool persist = true);
bool isTableFilterEnabled();
void cleanupBeforeRemoval(BlockSource& region, BlockPos const& pos, Block const& block);
std::optional<ItemStack> buildDropStack(IConstBlockSource const& region, BlockPos const& pos, Block const& block);

} // namespace tacz::server::workbench
