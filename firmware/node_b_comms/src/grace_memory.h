#pragma once

#include <Arduino.h>

void grace_memory_init();
bool grace_memory_set(const String& key, const String& value);
bool grace_memory_delete(const String& key);
void grace_memory_clear();
String grace_memory_list_json();
String grace_memory_prompt_block();
