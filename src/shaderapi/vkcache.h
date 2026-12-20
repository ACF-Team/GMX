// What vk13 keeps on disk between runs: compiled shaders and the pipeline cache.
// Lives in vk13cache next to the exe, -vknocache turns it off.

#pragma once

#include <stdint.h>
#include <string>
#include <vector>

bool VkCacheEnabled();
std::string VkCacheDir();

bool VkCacheLoad( const std::string &name, std::vector<uint8_t> &data );
void VkCacheSave( const std::string &name, const void *pData, size_t size );

uint64_t VkCacheHash( const void *pData, size_t size );
