#include <stdbool.h>

bool failure(const char *format, ...) __attribute__((format(printf, 1, 2)));
bool cooling_status(void);
bool cooling_update(int state, bool *pending);
bool cooling_restore(int state);
void cooling_close(void);
