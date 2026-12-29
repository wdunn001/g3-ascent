/* Host stand-in for Android system properties (s2_loader host tests only). */
#ifndef TEST_ANDROID_STUBS_SYSTEM_PROPERTIES_H
#define TEST_ANDROID_STUBS_SYSTEM_PROPERTIES_H

#define PROP_VALUE_MAX 92

int __system_property_set(const char *key, const char *value);
int __system_property_get(const char *key, char *value);

#endif