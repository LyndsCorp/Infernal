#include "lava.h"

static void placeholder(void) {
    infernal_return_type("int");
    infernal_return_value("1");
}

/* Registra una función válida y falla al registrar la siguiente. Infernal debe
 * revertir el registro parcial y permitir que try/catch capture el error. */
LAVA_MODULE {
    LAVA_REGISTER("first", placeholder, "");
    LAVA_REGISTER("invalid", placeholder, "x");
}
