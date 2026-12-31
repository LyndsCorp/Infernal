# Makefile para Infernal (intérprete modular)
# Uso:
#   make              - compila el intérprete y sus módulos .fire / bins / lava embebidos
#   make debug        - compila con logs de depuración (-DDEBUG)
#   make release      - compila optimizado para distribución (-O2, sin debug)
#   make min          - igual que 'make' pero sin las Lava embebidas
#   make minrelease   - igual que 'make release' pero sin las Lava embebidas
#   make config       - crea/edita los metadatos (VERSION, HELP, WELCOME, EDITION)
#   make test         - compila Infernal si es necesario y ejecuta los demos uno por uno
#   make clean        - elimina objetos y ejecutable (NO borra nada en config/)
#   make sanitize     - compila Infernal con AddressSanitizer y UBSan
#
# Instalación (sin sudo → usuario; con sudo → sistema):
#   make install         - instala SOLO el binario
#   make install-lava    - instala SOLO los módulos Lava (cabecera + .so)
#   make install-all     - instala binario + módulos Lava
#   make install-release - compila en release y luego instala SOLO el binario
#   make uninstall       - desinstala SOLO el binario
#   make uninstall-lava  - desinstala SOLO los módulos Lava
#   make uninstall-all   - desinstala binario + módulos Lava
#
#   make help         - muestra esta ayuda
# --------------------------------------------------------------------
# Configuración
# --------------------------------------------------------------------
CC       := gcc

# RELEASE_CLEAN=1: perfil de distribución sin rutas ni datos del equipo.
# En release solo se usa la búsqueda estándar del compilador/sistema para libffi.
ifeq ($(RELEASE_CLEAN),1)
unexport LD_RUN_PATH LIBRARY_PATH PKG_CONFIG_PATH PKG_CONFIG_LIBDIR \
         PKG_CONFIG_SYSROOT_DIR
# CPATH y CMAKE_PREFIX_PATH SÍ se consultan abajo para localizar ffi.h
# (un -I de compilación no deja rastro en el binario: build usa -g0 y
# -fno-record-gcc-switches). Lo que sí se evita es anclar -L/ruta
# personal en el enlace: ver FFI_LIBS_DEF más abajo.
endif

# --------------------------------------------------------------------
# libffi: detección automática de cabeceras y biblioteca.
#
# Orden de búsqueda (gana el primero que encuentre ffi.h / libffi):
#   1. FFI_CFLAGS / FFI_LIBS del entorno o de la línea de comandos
#   2. Directorios de $CPATH (ffi.h directo, o su prefijo padre) y $CMAKE_PREFIX_PATH
#      busca include/ffi.h y lib/libffi.{so,a} (también lib64 y multiarch)
#   3. Rutas del sistema: /usr/local, /usr, /opt/local
#   4. pkg-config libffi
#   5. Fallback: -lffi sin rutas extra
#
# Ejemplos:
#   CMAKE_PREFIX_PATH=/opt/mis-libs make
#   make FFI_CFLAGS=-I/opt/ffi/include FFI_LIBS="-L/opt/ffi/lib -lffi"
#   make ffi-info      (muestra lo detectado)
# --------------------------------------------------------------------
MULTIARCH := $(shell $(CC) -print-multiarch 2>/dev/null)

CPATH_DIRS     := $(subst :, ,$(CPATH))
CPATH_PREFIXES := $(patsubst %/,%,$(dir $(CPATH_DIRS)))
FFI_PREFIXES   := $(CPATH_PREFIXES) $(subst :, ,$(CMAKE_PREFIX_PATH)) /usr/local /usr /opt/local

FFI_HDR := $(firstword $(wildcard $(CPATH_DIRS:%=%/ffi.h)) \
             $(foreach p,$(FFI_PREFIXES),\
               $(wildcard $(p)/include/ffi.h) $(wildcard $(p)/include/$(MULTIARCH)/ffi.h)))
FFI_HDR_DIR := $(patsubst %/ffi.h,%,$(FFI_HDR))

FFI_LIB := $(firstword $(foreach p,$(FFI_PREFIXES),\
             $(wildcard $(p)/lib/libffi.so $(p)/lib/libffi.a \
                        $(p)/lib64/libffi.so $(p)/lib64/libffi.a \
                        $(p)/lib/$(MULTIARCH)/libffi.so $(p)/lib/$(MULTIARCH)/libffi.a)))
FFI_LIB_DIR := $(patsubst %/libffi.so,%,$(patsubst %/libffi.a,%,$(FFI_LIB)))

FFI_SYS_HDR := $(filter /usr/include% /usr/local/include%,$(FFI_HDR_DIR))
FFI_SYS_LIB := $(filter /usr/lib% /usr/local/lib% /lib% /usr/lib64%,$(FFI_LIB_DIR))
FFI_DET_CFLAGS := $(if $(FFI_HDR_DIR),$(if $(FFI_SYS_HDR),,-I$(FFI_HDR_DIR)))
# -L no incrusta la ruta en el binario (no se usa -rpath en LDFLAGS),
# así que se permite igual en release: solo afecta al enlazador en build-time.
FFI_DET_LIBS   := $(if $(FFI_LIB_DIR),$(if $(FFI_SYS_LIB),,-L$(FFI_LIB_DIR))) -lffi

FFI_PKG_OK := $(shell pkg-config --exists libffi 2>/dev/null && echo 1)
FFI_CFLAGS_DEF := $(if $(FFI_HDR_DIR),$(FFI_DET_CFLAGS),$(if $(FFI_PKG_OK),$(shell pkg-config --cflags libffi 2>/dev/null)))
FFI_LIBS_DEF   := $(if $(FFI_LIB_DIR),$(FFI_DET_LIBS),$(if $(FFI_PKG_OK),$(shell pkg-config --libs libffi 2>/dev/null),-lffi))

FFI_CFLAGS ?= $(FFI_CFLAGS_DEF)
FFI_LIBS   ?= $(FFI_LIBS_DEF)

# Por defecto: con debug info, sin logs
CFLAGS   := -Wall -Wextra -g -std=c11 -D_GNU_SOURCE $(FFI_CFLAGS)
LDFLAGS  := $(FFI_LIBS) -ldl -lm -rdynamic
INCDIRS  := -Isrc

SRCDIR       := src
BUILDDIR     := build
FIRE_SRC_DIR := config/infernal/fire
BIN_SRC_DIR  := config/infernal/bins
LAVA_EMBED_DIR := config/infernal/lava
FIRE_GEN_DIR := $(BUILDDIR)/gen_fire
BIN_GEN_DIR  := $(BUILDDIR)/gen_bins
LAVA_GEN_DIR := $(BUILDDIR)/gen_lava
LAVA_DIR     := lava
LAVA_BUILD   := $(BUILDDIR)/lava
META_DIR     := src/metadata
TARGET       := infernal

PREFIX ?= /
BINDIR ?= $(PREFIX)usr/bin
LAVA_SYSDIR ?= $(PREFIX)usr/share/infernal/lava

# Rutas de usuario (se expanden en el shell como $HOME/...)
USER_BIN_DIR := $$HOME/.local/bin
LAVA_USERDIR := $$HOME/.infernal/lava

# MIN=1 desactiva la inclusión de Lava embebidas
MIN ?= 0

# --------------------------------------------------------------------
# Valores por defecto
# --------------------------------------------------------------------
GZIP_EMBEDDED := 1

# --------------------------------------------------------------------
# Colores ANSI (respeta NO_COLOR; si está definida, aunque sea vacía,
# se desactivan los colores)
# --------------------------------------------------------------------
ifeq ($(origin NO_COLOR), undefined)
  RED    := \033[1;31m
  GREEN  := \033[1;32m
  YELLOW := \033[1;33m
  BLUE   := \033[1;34m
  MAGENTA:= \033[1;35m
  CYAN   := \033[1;36m
  BOLD   := \033[1m
  RESET  := \033[0m
else
  RED    :=
  GREEN  :=
  YELLOW :=
  BLUE   :=
  MAGENTA:=
  CYAN   :=
  BOLD   :=
  RESET  :=
endif

# --------------------------------------------------------------------
# Leer configuración solo si estamos compilando (no en clean/help/...)
# --------------------------------------------------------------------
ifeq ($(filter clean distclean help config,$(MAKECMDGOALS)),)
  GZIP_CONFIG := config/gzip-embedded.bool
  ifeq ($(wildcard $(GZIP_CONFIG)),)
    $(warning Archivo $(GZIP_CONFIG) no encontrado. Se usará compresión gzip por defecto (true).)
  else
    GZIP_VAL := $(shell cat $(GZIP_CONFIG) | tr '[:upper:]' '[:lower:]')
    ifeq ($(GZIP_VAL),true)
      GZIP_EMBEDDED := 1
    else ifeq ($(GZIP_VAL),false)
      GZIP_EMBEDDED := 0
    else
      $(warning $(GZIP_CONFIG) contiene '$(GZIP_VAL)' en lugar de 'true' o 'false'. Se usará compresión gzip por defecto (true).)
      GZIP_EMBEDDED := 1
    endif
  endif

  ifeq ($(GZIP_EMBEDDED),1)
    $(info Compresión gzip de binarios embebidos: ACTIVADA)
    $(info La descompresión en ejecución usará zlib del sistema (carga dinámica).)
  else
    $(info Compresión gzip de binarios embebidos: DESACTIVADA)
  endif
  ifneq ($(MIN),1)
    $(info Lava embebidas detectadas: $(words $(wildcard $(LAVA_EMBED_DIR)/*.lava.c)) módulo(s))
  else
    $(info Lava embebidas: DESACTIVADAS (modo MIN))
  endif
endif

# --------------------------------------------------------------------
# Búsqueda automática de fuentes
# --------------------------------------------------------------------
SOURCES  := $(shell find $(SRCDIR) -name '*.c')
OBJECTS  := $(patsubst $(SRCDIR)/%.c, $(BUILDDIR)/%.o, $(SOURCES))

# Módulos .fire (si existen)
FIRE_FILES    := $(wildcard $(FIRE_SRC_DIR)/*.fire)
FIRE_GEN_SRCS := $(patsubst $(FIRE_SRC_DIR)/%.fire, $(FIRE_GEN_DIR)/%.fire.c, $(FIRE_FILES))
FIRE_GEN_OBJS := $(FIRE_GEN_SRCS:.c=.o)

# Módulos binarios (bins)
BIN_FILES    := $(wildcard $(BIN_SRC_DIR)/*)
BIN_GEN_SRCS := $(patsubst $(BIN_SRC_DIR)/%, $(BIN_GEN_DIR)/%.c, $(BIN_FILES))
BIN_GEN_OBJS := $(BIN_GEN_SRCS:.c=.o)

# Librerías Lava (dev, no embebidas)
LAVA_FILES := $(wildcard $(LAVA_DIR)/*.c)
LAVA_SOS   := $(patsubst $(LAVA_DIR)/%.c, $(LAVA_BUILD)/%.lava, $(LAVA_FILES))

# Lava embebidas (solo si MIN != 1)
ifneq ($(MIN),1)
LAVA_EMBED_SRCS   := $(wildcard $(LAVA_EMBED_DIR)/*.lava.c)
LAVA_EMBED_SOS    := $(patsubst $(LAVA_EMBED_DIR)/%.lava.c, $(LAVA_GEN_DIR)/%.lava, $(LAVA_EMBED_SRCS))
LAVA_EMBED_GEN    := $(LAVA_EMBED_SOS:.lava=.lava.c)
LAVA_EMBED_OBJS   := $(LAVA_EMBED_GEN:.c=.o)
endif
# La tabla de módulos Lava SIEMPRE existe (vacía si no hay módulos embebidos).
# Así embedded_lava_modules tiene una única definición fuerte en todos los perfiles.
LAVA_EMBED_TABLE_SRC := $(BUILDDIR)/embedded_lava_table.c
LAVA_EMBED_TABLE_OBJ := $(LAVA_EMBED_TABLE_SRC:.c=.o)

# Tabla de módulos embebidos Fire+Bins (auto-generada)
EMBED_TABLE_SRC := $(BUILDDIR)/embedded_table.c
EMBED_TABLE_OBJ := $(EMBED_TABLE_SRC:.c=.o)

# Metadatos embebidos
META_FILES    := VERSION HELP WELCOME EDITION
META_SRCS     := $(patsubst %, $(BUILDDIR)/metadata_%.c, $(META_FILES))
META_OBJS     := $(META_SRCS:.c=.o)
META_HUB_SRC  := $(BUILDDIR)/metadata.c
META_HUB_OBJ  := $(META_HUB_SRC:.c=.o)

# Todos los objetos finales
ALL_OBJS := $(OBJECTS) $(EMBED_TABLE_OBJ) $(META_OBJS) $(META_HUB_OBJ)
ifneq ($(FIRE_FILES),)
ALL_OBJS += $(FIRE_GEN_OBJS)
endif
ifneq ($(BIN_FILES),)
ALL_OBJS += $(BIN_GEN_OBJS)
endif
ALL_OBJS += $(LAVA_EMBED_TABLE_OBJ)
ifneq ($(MIN),1)
ifneq ($(LAVA_EMBED_SRCS),)
ALL_OBJS += $(LAVA_EMBED_OBJS)
endif
endif

# Archivos de dependencias automáticas
DEPS := $(ALL_OBJS:.o=.d)

# --------------------------------------------------------------------
# Reglas principales
# --------------------------------------------------------------------
.PHONY: all check-tools check-ffi clean clean-lava help test hardtest sanitize \
        debug release config install install-all install-lava install-release \
        uninstall uninstall-all uninstall-lava re rerelease lava min minrelease ffi-info

all: check-tools check-ffi $(TARGET)

# --------------------------------------------------------------------
# Enlace del binario final
# --------------------------------------------------------------------
$(TARGET): $(ALL_OBJS)
	@printf "$(CYAN)[LD]$(RESET)   $@\n"
	@$(CC) $(ALL_OBJS) -o $@ $(LDFLAGS)

# --------------------------------------------------------------------
# Compilación genérica de src/*.c -> build/*.o
# --------------------------------------------------------------------
$(BUILDDIR)/%.o: $(SRCDIR)/%.c
	@mkdir -p $(dir $@)
	@printf "$(CYAN)[CC]$(RESET)   $<\n"
	@$(CC) $(CFLAGS) $(INCDIRS) -MMD -MP -c $< -o $@

min:
	$(MAKE) MIN=1

minrelease:
	+$(MAKE) RELEASE_CLEAN=1 \
		CFLAGS='-Wall -Wextra -std=c11 -D_GNU_SOURCE $$(FFI_CFLAGS) -O2 -DNDEBUG -g0 -fno-ident -fno-record-gcc-switches -ffile-prefix-map=$$(CURDIR)=. -fmacro-prefix-map=$$(CURDIR)=. -fdebug-prefix-map=$$(CURDIR)=.' \
		LDFLAGS='$$(FFI_LIBS) -ldl -lm -rdynamic -Wl,--build-id=none -s'

# --------------------------------------------------------------------
# Comprobación de herramientas y libffi
#
# Se rodean de una línea en blanco al principio y al final para que
# queden visualmente separados del resto de la salida de compilación.
# --------------------------------------------------------------------
check-tools:
	@echo ""
	@printf "$(CYAN)[CHECK]$(RESET) herramientas... "
	@for tool in $(firstword $(CC)) od sed tr mkdir basename cat; do \
		if ! command -v $$tool >/dev/null 2>&1; then \
			printf "$(RED)FALTA$(RESET)\n"; \
			printf "$(RED)Error: falta la herramienta '$$tool' necesaria para compilar.$(RESET)\n"; \
			exit 1; \
		fi; \
	done; \
	if [ "$(GZIP_EMBEDDED)" = "1" ]; then \
		if ! command -v gzip >/dev/null 2>&1; then \
			printf "$(RED)FALTA$(RESET)\n"; \
			printf "$(RED)Error: gzip es necesario para comprimir los binarios embebidos.$(RESET)\n"; \
			printf "$(YELLOW)Puedes desactivar la compresión con GZIP_EMBEDDED=0 o instalando gzip.$(RESET)\n"; \
			exit 1; \
		fi; \
	fi; \
	printf "$(GREEN)OK$(RESET)\n"

check-ffi:
	@printf "$(CYAN)[CHECK]$(RESET) libffi... "
	@mkdir -p $(BUILDDIR)
	@tmp=$(BUILDDIR)/.ffi-check-$$$$; \
	if printf '#include <ffi.h>\nint main(void){return 0;}\n' | $(CC) $(CFLAGS) -x c - $(FFI_LIBS) -o $$tmp >/dev/null 2>&1; then \
		rm -f $$tmp; \
		printf "$(GREEN)OK$(RESET)\n"; \
		echo ""; \
	else \
		rm -f $$tmp; \
		printf "$(RED)FALTA$(RESET)\n"; \
		printf "$(RED)Error: Infernal necesita libffi con sus cabeceras de desarrollo (ffi.h) y biblioteca enlazable.$(RESET)\n"; \
		printf "$(RED)Instálalo con el paquete de desarrollo de libffi de tu distribución.$(RESET)\n"; \
		printf "$(YELLOW)Si libffi está en una ruta no estándar, define CMAKE_PREFIX_PATH o FFI_CFLAGS/FFI_LIBS (make ffi-info muestra lo detectado).$(RESET)\n"; \
		exit 1; \
	fi

ffi-info:
	@echo "CMAKE_PREFIX_PATH = $(CMAKE_PREFIX_PATH)"
	@echo "Cabeceras ffi.h:   $(if $(FFI_HDR),$(FFI_HDR),no encontradas en los prefijos)"
	@echo "Biblioteca libffi: $(if $(FFI_LIB),$(FFI_LIB),no encontrada en los prefijos)"
	@echo "pkg-config libffi: $(if $(FFI_PKG_OK),sí,no)"
	@echo "FFI_CFLAGS = $(FFI_CFLAGS)"
	@echo "FFI_LIBS   = $(FFI_LIBS)"

debug:
	$(MAKE) CFLAGS='$(CFLAGS) -DDEBUG'

release:
	+$(MAKE) RELEASE_CLEAN=1 \
		CFLAGS='-Wall -Wextra -std=c11 -D_GNU_SOURCE $$(FFI_CFLAGS) -O2 -DNDEBUG -g0 -fno-ident -fno-record-gcc-switches -ffile-prefix-map=$$(CURDIR)=. -fmacro-prefix-map=$$(CURDIR)=. -fdebug-prefix-map=$$(CURDIR)=.' \
		LDFLAGS='$$(FFI_LIBS) -ldl -lm -rdynamic -Wl,--build-id=none -s'

# --------------------------------------------------------------------
# Reglas para módulos .fire (sin comprimir)
# --------------------------------------------------------------------
ifneq ($(FIRE_FILES),)
$(FIRE_GEN_DIR)/%.fire.c: $(FIRE_SRC_DIR)/%.fire
	@mkdir -p $(dir $@)
	@printf "$(BLUE)[OD]$(RESET)   $< $(BOLD)→$(RESET) $@\n"
	@name=$$(basename $@ .fire.c); \
	sanename=$$(echo $${name} | tr '-' '_'); \
	echo "unsigned char config_infernal_fire_$${sanename}[] = {" > $@; \
	od -A n -t x1 -v < "$<" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]\{1,\}/, 0x/g' -e 's/^, //' -e 's/^/0x/' -e 's/$$/,/' >> $@; \
	echo "};" >> $@; \
	echo "unsigned int config_infernal_fire_$${sanename}_len = sizeof(config_infernal_fire_$${sanename});" >> $@

$(FIRE_GEN_DIR)/%.o: $(FIRE_GEN_DIR)/%.c
	@mkdir -p $(dir $@)
	@printf "$(CYAN)[CC]$(RESET)   $< $(MAGENTA)(embedded fire)$(RESET)\n"
	@$(CC) $(CFLAGS) -c $< -o $@
endif

# --------------------------------------------------------------------
# Reglas para módulos binarios (bins) con compresión opcional
# --------------------------------------------------------------------
ifneq ($(BIN_FILES),)
$(BIN_GEN_DIR)/%.c: $(BIN_SRC_DIR)/%
	@mkdir -p $(dir $@)
	@printf "$(BLUE)[BIN]$(RESET)  $< $(BOLD)→$(RESET) $@\n"
	@name=$$(basename $<); \
	sanename=$$(echo $${name} | tr '-' '_'); \
	if [ $(GZIP_EMBEDDED) -eq 1 ]; then \
	  echo "unsigned char config_infernal_bins_$${sanename}[] = {" > $@; \
	  gzip -c < "$<" | od -A n -t x1 -v | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]\{1,\}/, 0x/g' -e 's/^, //' -e 's/^/0x/' -e 's/$$/,/' >> $@; \
	  echo "};" >> $@; \
	  echo "unsigned int config_infernal_bins_$${sanename}_len = sizeof(config_infernal_bins_$${sanename});" >> $@; \
	else \
	  echo "unsigned char config_infernal_bins_$${sanename}[] = {" > $@; \
	  od -A n -t x1 -v < "$<" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]\{1,\}/, 0x/g' -e 's/^, //' -e 's/^/0x/' -e 's/$$/,/' >> $@; \
	  echo "};" >> $@; \
	  echo "unsigned int config_infernal_bins_$${sanename}_len = sizeof(config_infernal_bins_$${sanename});" >> $@; \
	fi

$(BIN_GEN_DIR)/%.o: $(BIN_GEN_DIR)/%.c
	@mkdir -p $(dir $@)
	@printf "$(CYAN)[CC]$(RESET)   $< $(MAGENTA)(embedded bin)$(RESET)\n"
	@$(CC) $(CFLAGS) -c $< -o $@
endif

# --------------------------------------------------------------------
# Reglas para Lava EMBEBIDAS (config/infernal/lava/*.lava.c)
#
# Flujo:
#   config/infernal/lava/foo.lava.c  (C fuente del módulo Lava)
#        |  $(CC) -fPIC -shared -I$(LAVA_DIR)
#        v
#   build/gen_lava/foo.lava           (shared object)
#        |  od -> bytes
#        v
#   build/gen_lava/foo.lava.c         (array unsigned char)
#        |  $(CC)
#        v
#   build/gen_lava/foo.lava.o         (objeto enlazado en el binario)
#
# En runtime se cargan con memfd_create + /proc/self/fd/N (Linux).
# --------------------------------------------------------------------
ifneq ($(MIN),1)
ifneq ($(LAVA_EMBED_SRCS),)
$(LAVA_GEN_DIR)/%.lava: $(LAVA_EMBED_DIR)/%.lava.c
	@mkdir -p $(dir $@)
	@printf "$(MAGENTA)[LAVA-EMB]$(RESET) $< $(BOLD)→$(RESET) $@\n"
	@$(CC) $(CFLAGS) -fPIC -shared -I$(LAVA_DIR) -o $@ $<

$(LAVA_GEN_DIR)/%.lava.c: $(LAVA_GEN_DIR)/%.lava
	@printf "$(MAGENTA)[LAVA-GEN]$(RESET) $< $(BOLD)→$(RESET) $@\n"
	@name=$$(basename $@ .lava.c); \
	sanename=$$(echo $${name} | tr '-' '_'); \
	echo "unsigned char config_infernal_lava_$${sanename}[] = {" > $@; \
	od -A n -t x1 -v < "$<" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]\{1,\}/, 0x/g' -e 's/^, //' -e 's/^/0x/' -e 's/$$/,/' >> $@; \
	echo "};" >> $@; \
	echo "unsigned int config_infernal_lava_$${sanename}_len = sizeof(config_infernal_lava_$${sanename});" >> $@

$(LAVA_GEN_DIR)/%.o: $(LAVA_GEN_DIR)/%.c
	@printf "$(CYAN)[CC]$(RESET)   $< $(MAGENTA)(lava-emb)$(RESET)\n"
	@$(CC) $(CFLAGS) $(INCDIRS) -c $< -o $@

endif
endif

# Tabla Lava (siempre)
$(LAVA_EMBED_TABLE_SRC): $(LAVA_EMBED_SOS)
	@mkdir -p $(dir $@)
	@printf "$(BLUE)[GEN]$(RESET)  $@\n"
	@echo '// Auto-generated embedded Lava module table' > $@
	@echo '#include <stddef.h>' >> $@
	@echo '#include "embedded/embedded.h"' >> $@
	@for f in $(LAVA_EMBED_SRCS); do \
		name=$$(basename $$f .lava.c); \
		sanename=$$(echo $${name} | tr '-' '_'); \
		echo "extern unsigned char config_infernal_lava_$${sanename}[];" >> $@; \
		echo "extern unsigned int config_infernal_lava_$${sanename}_len;" >> $@; \
	done
	@echo '' >> $@
	@echo 'EmbeddedLavaModule embedded_lava_modules[] = {' >> $@
	@for f in $(LAVA_EMBED_SRCS); do \
		name=$$(basename $$f .lava.c); \
		sanename=$$(echo $${name} | tr '-' '_'); \
		echo "  {\"$$name\", config_infernal_lava_$${sanename}, &config_infernal_lava_$${sanename}_len}," >> $@; \
	done
	@echo '  {NULL, NULL, NULL}' >> $@
	@echo '};' >> $@

$(LAVA_EMBED_TABLE_OBJ): $(LAVA_EMBED_TABLE_SRC)
	@printf "$(CYAN)[CC]$(RESET)   $<\n"
	@$(CC) $(CFLAGS) $(INCDIRS) -c $< -o $@


# --------------------------------------------------------------------
# Reglas para librerías Lava dev (lava/*.c -> build/lava/*.lava)
# --------------------------------------------------------------------
ifneq ($(LAVA_FILES),)
$(LAVA_BUILD)/%.lava: $(LAVA_DIR)/%.c
	@mkdir -p $(dir $@)
	@printf "$(MAGENTA)[LAVA]$(RESET) $< $(BOLD)→$(RESET) $@\n"
	@$(CC) $(CFLAGS) -fPIC -shared -I$(LAVA_DIR) -o $@ $<
endif

# --------------------------------------------------------------------
# Tabla de módulos embebidos Fire+Bins (con indicador de compresión)
# --------------------------------------------------------------------
$(EMBED_TABLE_SRC): $(FIRE_FILES) $(BIN_FILES)
	@mkdir -p $(dir $@)
	@printf "$(BLUE)[GEN]$(RESET)  $@\n"
	@echo '// Auto-generated embedded module table' > $@
	@echo '#include <stddef.h>' >> $@
	@echo '#include "embedded/embedded.h"' >> $@
	@for f in $(FIRE_FILES); do \
		name=$$(basename $$f .fire); \
		sanename=$$(echo $${name} | tr '-' '_'); \
		echo "extern unsigned char config_infernal_fire_$${sanename}[];" >> $@; \
		echo "extern unsigned int config_infernal_fire_$${sanename}_len;" >> $@; \
	done
	@for f in $(BIN_FILES); do \
		name=$$(basename $$f); \
		sanename=$$(echo $${name} | tr '-' '_'); \
		echo "extern unsigned char config_infernal_bins_$${sanename}[];" >> $@; \
		echo "extern unsigned int config_infernal_bins_$${sanename}_len;" >> $@; \
	done
	@echo '' >> $@
	@echo 'EmbeddedModule embedded_modules[] = {' >> $@
	@for f in $(FIRE_FILES); do \
		name=$$(basename $$f .fire); \
		sanename=$$(echo $${name} | tr '-' '_'); \
		echo "  {\"$$name\", config_infernal_fire_$${sanename}, &config_infernal_fire_$${sanename}_len, 0}," >> $@; \
	done
	@for f in $(BIN_FILES); do \
		name=$$(basename $$f); \
		sanename=$$(echo $${name} | tr '-' '_'); \
		echo "  {\"$$name\", config_infernal_bins_$${sanename}, &config_infernal_bins_$${sanename}_len, $(GZIP_EMBEDDED)}," >> $@; \
	done
	@echo '  {NULL, NULL, NULL, 0}' >> $@
	@echo '};' >> $@

$(EMBED_TABLE_OBJ): $(EMBED_TABLE_SRC)
	@printf "$(CYAN)[CC]$(RESET)   $<\n"
	@$(CC) $(CFLAGS) $(INCDIRS) -c $< -o $@

# --------------------------------------------------------------------
# Reglas para metadatos
# --------------------------------------------------------------------
$(BUILDDIR)/metadata_%.c: $(META_DIR)/%
	@mkdir -p $(dir $@)
	@printf "$(BLUE)[META]$(RESET) $<\n"
	@name=$*; \
	sanename=$$(echo $${name} | tr '-' '_'); \
	echo "unsigned char metadata_$${sanename}[] = {" > $@; \
	od -A n -t x1 -v < "$<" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]\{1,\}/, 0x/g' -e 's/^, //' -e 's/^/0x/' -e 's/$$/,/' >> $@; \
	echo "0x00 };" >> $@; \
	echo "unsigned int metadata_$${sanename}_len = sizeof(metadata_$${sanename}) - 1;" >> $@

$(BUILDDIR)/metadata_%.o: $(BUILDDIR)/metadata_%.c
	@printf "$(CYAN)[CC]$(RESET)   $< $(MAGENTA)(metadata)$(RESET)\n"
	@$(CC) $(CFLAGS) -c $< -o $@

$(META_HUB_SRC): $(patsubst %, $(META_DIR)/%, $(META_FILES))
	@mkdir -p $(dir $@)
	@printf "$(BLUE)[GEN]$(RESET)  $@\n"
	@echo '// Auto-generated embedded metadata hub' > $@
	@echo '#include <string.h>' >> $@
	@echo '#include <stddef.h>' >> $@
	@for f in $(META_FILES); do \
		name=$$f; \
		sanename=$$(echo $${name} | tr '-' '_'); \
		echo "extern unsigned char metadata_$${sanename}[];" >> $@; \
		echo "extern unsigned int metadata_$${sanename}_len;" >> $@; \
	done
	@echo '' >> $@
	@echo 'const char* get_metadata(const char *type) {' >> $@
	@echo '    if (strcmp(type, "VERSION") == 0) return (const char*)metadata_VERSION;' >> $@
	@echo '    if (strcmp(type, "HELP") == 0) return (const char*)metadata_HELP;' >> $@
	@echo '    if (strcmp(type, "WELCOME") == 0) return (const char*)metadata_WELCOME;' >> $@
	@echo '    if (strcmp(type, "EDITION") == 0) return (const char*)metadata_EDITION;' >> $@
	@echo '    return NULL;' >> $@
	@echo '}' >> $@

$(META_HUB_OBJ): $(META_HUB_SRC)
	@printf "$(CYAN)[CC]$(RESET)   $<\n"
	@$(CC) $(CFLAGS) $(INCDIRS) -c $< -o $@

# Incluir dependencias automáticas si existen
-include $(DEPS)

# --------------------------------------------------------------------
# Objetivo config: crea metadatos si faltan y los abre con el editor
# --------------------------------------------------------------------
config:
	@mkdir -p $(META_DIR)
	@for f in $(META_FILES); do \
		if [ ! -f $(META_DIR)/$$f ]; then \
			printf "$(YELLOW)Creando $(META_DIR)/$$f con contenido por defecto...$(RESET)\n"; \
			case $$f in \
				VERSION) echo "1.x" > $(META_DIR)/$$f ;; \
				EDITION) echo "Infernal 1.x (Rama)\n──────────────────────────────────────────────\n\nVersión:           1.x\nEdición:           Para tu app\nArquitectura:      La de tu PC (puedes verlo con uname -m)\nSistema operativo: POSIX (Linux, macOS)\n\nDistribuido por:   Tu Nombre O Apodo\nProyecto:          Tu proyecto\nLicencia:          GPL v3+\n\nCódigo fuente:        https://github.com/tu-user/tu-repo-fork/tree/rama-release\nRepositorio:          https://github.com/tu-user/tu-repo-fork\nRepositorio oficial:  https://github.com/LyndsCorp/Infernal\nDocumentación:        https://github.com/LyndsCorp/Infernal-Documentation\n\nCopyright (C) AÑO Tu empresa/organizacion/nombre" > $(META_DIR)/$$f ;; \
				HELP) echo "Infernal - lenguaje de scripting inspirado en Bash + Lua + Python.\n\nUso:\n  infernal <script.inf> [flags...]\n\nOpciones:\n  --help       Muestra esta ayuda.\n  --version    Muestra la versión del intérprete.\n  --edition    Muestra la edición del intérprete.\n\nSin argumentos muestra el mensaje de bienvenida.\n\nDocumentación: https://github.com/LyndsCorp/Infernal-Documentation" > $(META_DIR)/$$f ;; \
				WELCOME) echo "¡Bienvenido a Infernal!\n\nEscribe infernal --help para recibir ayuda.\n\nInfernal es un lenguaje de programación inspirado en Bash + Lua + Python.\n\nCopyright (C), GPL v3+, Lynds Corp." > $(META_DIR)/$$f ;; \
			esac; \
		fi; \
	done
	@printf "$(CYAN)Abriendo metadatos para editar...$(RESET)\n"
	@if [ -z "$$EDITOR" ]; then EDITOR=nano; fi; \
	$$EDITOR $(META_DIR)/VERSION $(META_DIR)/EDITION $(META_DIR)/HELP $(META_DIR)/WELCOME

# --------------------------------------------------------------------
# Limpieza
# --------------------------------------------------------------------
clean:
	@printf "$(RED)[CLEAN]$(RESET)\n"
	@rm -rf $(BUILDDIR) $(TARGET)
	@echo "rm -rf build infernal"
	@printf "$(GREEN)✓$(RESET) Objetos y binario eliminados.\n"

clean-lava:
	@printf "$(RED)[CLEAN]$(RESET)\n"
	@rm -rf build/lava/ $(TARGET)
	@echo "rm -rf build/lava/"
	@printf "$(GREEN)✓$(RESET) Lava limpiados.\n"

# --------------------------------------------------------------------
# Ayuda
# --------------------------------------------------------------------
help:
	@printf "$(BOLD)Infernal Makefile$(RESET)\n"
	@printf "$(BOLD)-----------------$(RESET)\n"
	@printf "$(BOLD)Objetivos de compilación:$(RESET)\n"
	@printf "             : (vacío; solo ejecuta 'make') hace lo mismo que 'make all'\n"
	@printf "  $(GREEN)all$(RESET)        : compila el intérprete (por defecto)\n"
	@printf "  $(GREEN)min$(RESET)        : igual que 'all' pero sin las Lava embebidas\n"
	@printf "  $(GREEN)debug$(RESET)      : compila con soporte de depuración (-DDEBUG)\n"
	@printf "  $(GREEN)release$(RESET)    : compila optimizado para distribución (-O2, sin debug)\n"
	@printf "  $(GREEN)minrelease$(RESET) : igual que 'release' pero sin las Lava embebidas\n"
	@printf "  $(GREEN)clean$(RESET)      : elimina objetos (build/) y el ejecutable (infernal) (no toca config/)\n"
	@printf "  $(GREEN)clean-lava$(RESET) : elimina solo los módulos Lava dev (build/lava/)\n"
	@printf "  $(GREEN)ffi-info$(RESET)   : muestra las rutas de libffi detectadas\n"
	@printf "  $(GREEN)config$(RESET)     : crea o edita los metadatos (VERSION, HELP, WELCOME, EDITION)\n"
	@printf "  $(GREEN)test$(RESET)       : compila Infernal si es necesario y ejecuta los demos uno por uno\n"
	@printf "  $(GREEN)hardtest$(RESET)   : compila y ejecuta unitarios, CLI, lenguaje, errores y demos\n"
	@printf "  $(GREEN)sanitize$(RESET)   : compila Infernal con AddressSanitizer y UBSan\n"
	@printf "  $(GREEN)lava$(RESET)       : compila solo las librerías Lava de desarrollo (lava/*.c -> build/lava/*.lava)\n"
	@printf "  $(GREEN)re$(RESET)         : 'clean' + 'all'\n"
	@printf "  $(GREEN)rerelease$(RESET)  : 'clean' + 'release'\n"
	@printf "  $(GREEN)help$(RESET)       : muestra esta ayuda\n"
	@echo
	@echo
	@printf "$(BOLD)Instalación (sin sudo → usuario; con sudo → sistema):$(RESET)\n"
	@printf "  $(GREEN)make install$(RESET)            : instala $(BOLD)SOLO$(RESET) el binario (no instala Lava)\n"
	@printf "  $(GREEN)make install-lava$(RESET)       : instala $(BOLD)SOLO$(RESET) los módulos Lava (cabecera + .so)\n"
	@printf "  $(GREEN)make install-all$(RESET)        : instala binario $(BOLD)+$(RESET) módulos Lava\n"
	@printf "  $(GREEN)make install-release$(RESET)    : compila en release y luego instala $(BOLD)SOLO$(RESET) el binario\n"
	@printf "  $(GREEN)make uninstall$(RESET)          : desinstala $(BOLD)SOLO$(RESET) el binario\n"
	@printf "  $(GREEN)make uninstall-lava$(RESET)     : desinstala $(BOLD)SOLO$(RESET) los módulos Lava\n"
	@printf "  $(GREEN)make uninstall-all$(RESET)      : desinstala binario $(BOLD)+$(RESET) módulos Lava\n"
	@printf "  $(GREEN)sudo make install$(RESET)       : instala el binario para el sistema\n"
	@printf "  $(GREEN)sudo make install-all$(RESET)   : instala binario + Lava para el sistema\n"
	@printf "  $(GREEN)sudo make install PREFIX=/mnt/ROOT/$(RESET): instala en un PREFIX personalizado\n"
	@echo
	@printf "· Sin sudo → $(BOLD)$$HOME/.local/bin$(RESET) y $(BOLD)$$HOME/.infernal/lava$(RESET)\n"
	@printf "· Con sudo → $(BOLD)$(BINDIR)$(RESET) y $(BOLD)$(LAVA_SYSDIR)$(RESET)\n"
	@printf "· Recuerda poner la / final en PREFIX.\n"
	@printf "· 'make install' no recompila si $(TARGET) ya está construido.\n"
	@printf "· Para forzar release: 'make install-release' o 'make release && make install'.\n"
	@echo
	@echo
	@printf "$(BOLD)Estadísticas:$(RESET)\n"
	@printf "  Archivos fuente (.c): %d\n" $(words $(SOURCES))
	@printf "  Módulos .fire embebidos: %d\n" $(words $(FIRE_FILES))
	@printf "  Binarios embebidos: %d\n" $(words $(BIN_FILES))
	@printf "  Librerías Lava dev (.c): %d\n" $(words $(LAVA_FILES))
	@printf "  Librerías Lava embebidas (.lava.c): %d\n" $(words $(LAVA_EMBED_SRCS))
	@printf "  Versión: "
	@cat src/metadata/VERSION || echo "No disponible"
	@echo

test: $(TARGET)
	@for file in demos/*.inf; do \
		printf "$(CYAN)[TEST]$(RESET) $$file\n"; \
		TERM=$${TERM:-xterm} SHELL=$${SHELL:-/bin/sh} ./$(TARGET) $$file || exit 1; \
	done

hardtest: $(TARGET)
	@bash tests/run_tests.sh

sanitize:
	$(MAKE) clean
	$(MAKE) CFLAGS='$(CFLAGS) -fsanitize=address,undefined -fno-omit-frame-pointer' \
	        LDFLAGS='$(LDFLAGS) -fsanitize=address,undefined' all
	$(MAKE) test

lava: $(LAVA_SOS)

# --------------------------------------------------------------------
# Instalación y desinstalación
#
# Convención:
#   install           → SOLO binario
#   install-lava      → SOLO módulos Lava (cabecera + .so)
#   install-all       → binario + módulos Lava
#   install-release   → release build + SOLO binario
#
#   uninstall         → SOLO binario
#   uninstall-lava    → SOLO módulos Lava
#   uninstall-all     → binario + módulos Lava
#
# Sin sudo → usuario ($$HOME/.local/bin, $$HOME/.infernal/lava)
# Con sudo → sistema ($(PREFIX)usr/bin, $(PREFIX)usr/share/infernal/lava)
#
# 'install' NO recompila si $(TARGET) ya está construido. Si quieres
# forzar un binario release antes de instalar, usa 'install-release'.
# --------------------------------------------------------------------

# --- install: SOLO binario ---
install: $(TARGET)
	@if [ "$$(id -u)" -eq 0 ]; then \
		printf "$(YELLOW)[INSTALL ROOT]$(RESET) $(BINDIR)/$(TARGET)\n"; \
		install -Dm755 $(TARGET) $(BINDIR)/$(TARGET); \
		printf "$(GREEN)✓ Binario instalado (sistema).$(RESET)\n"; \
	else \
		printf "$(GREEN)[INSTALL USER]$(RESET) $(USER_BIN_DIR)/$(TARGET)\n"; \
		mkdir -p "$(USER_BIN_DIR)"; \
		install -Dm755 $(TARGET) "$(USER_BIN_DIR)/$(TARGET)"; \
		printf "$(GREEN)✓ Binario instalado (usuario).$(RESET)\n"; \
		printf "$(YELLOW)Asegúrate de que $(USER_BIN_DIR) está en tu PATH.$(RESET)\n"; \
	fi

# --- install-release: compila en release y luego instala SOLO binario ---
install-release:
	@$(MAKE) release
	@$(MAKE) install

# --- install-lava: SOLO módulos Lava (construye si faltan) ---
install-lava: $(LAVA_SOS)
	@if [ -z "$(strip $(LAVA_SOS))" ]; then \
		printf "$(YELLOW)[SKIP]$(RESET) No hay módulos Lava en $(LAVA_DIR)/\n"; \
	else \
		if [ "$$(id -u)" -eq 0 ]; then \
			printf "$(YELLOW)[INSTALL ROOT]$(RESET) $(LAVA_SYSDIR)/\n"; \
			mkdir -p $(LAVA_SYSDIR); \
			if [ -f "$(LAVA_DIR)/lava.h" ]; then \
				install -Dm644 $(LAVA_DIR)/lava.h $(LAVA_SYSDIR)/lava.h; \
			else \
				printf "$(YELLOW)[WARN]$(RESET) $(LAVA_DIR)/lava.h no existe, no se instala\n"; \
			fi; \
			for so in $(LAVA_SOS); do \
				printf "$(YELLOW)[INSTALL ROOT]$(RESET) $(LAVA_SYSDIR)/$$(basename $$so)\n"; \
				install -Dm644 $$so $(LAVA_SYSDIR)/$$(basename $$so); \
			done; \
			printf "$(GREEN)✓ Módulos Lava instalados (sistema).$(RESET)\n"; \
		else \
			printf "$(GREEN)[INSTALL USER]$(RESET) $(LAVA_USERDIR)/\n"; \
			mkdir -p "$(LAVA_USERDIR)"; \
			if [ -f "$(LAVA_DIR)/lava.h" ]; then \
				install -Dm644 $(LAVA_DIR)/lava.h "$(LAVA_USERDIR)/lava.h"; \
			else \
				printf "$(YELLOW)[WARN]$(RESET) $(LAVA_DIR)/lava.h no existe, no se instala\n"; \
			fi; \
			for so in $(LAVA_SOS); do \
				printf "$(GREEN)[INSTALL USER]$(RESET) $(LAVA_USERDIR)/$$(basename $$so)\n"; \
				install -Dm644 $$so "$(LAVA_USERDIR)/$$(basename $$so)"; \
			done; \
			printf "$(GREEN)✓ Módulos Lava instalados (usuario).$(RESET)\n"; \
		fi; \
	fi

# --- install-all: binario + Lava ---
install-all: install install-lava
	@printf "$(GREEN)✓ Instalación completa (binario + Lava).$(RESET)\n"

# --- uninstall: SOLO binario ---
uninstall:
	@if [ "$$(id -u)" -eq 0 ]; then \
		printf "$(YELLOW)[UNINSTALL ROOT]$(RESET) $(BINDIR)/$(TARGET)\n"; \
		rm -f $(BINDIR)/$(TARGET); \
		printf "$(GREEN)✓ Binario desinstalado (sistema).$(RESET)\n"; \
	else \
		printf "$(GREEN)[UNINSTALL USER]$(RESET) $(USER_BIN_DIR)/$(TARGET)\n"; \
		rm -f "$(USER_BIN_DIR)/$(TARGET)"; \
		printf "$(GREEN)✓ Binario desinstalado (usuario).$(RESET)\n"; \
	fi

# --- uninstall-lava: SOLO módulos Lava ---
uninstall-lava:
	@if [ "$$(id -u)" -eq 0 ]; then \
		printf "$(YELLOW)[UNINSTALL ROOT]$(RESET) $(LAVA_SYSDIR)/\n"; \
		rm -f $(LAVA_SYSDIR)/lava.h; \
		for so in $(LAVA_SOS); do \
			rm -f $(LAVA_SYSDIR)/$$(basename $$so); \
		done; \
		rmdir $(LAVA_SYSDIR) 2>/dev/null || true; \
		printf "$(GREEN)✓ Módulos Lava desinstalados (sistema).$(RESET)\n"; \
	else \
		printf "$(GREEN)[UNINSTALL USER]$(RESET) $(LAVA_USERDIR)/\n"; \
		rm -f "$(LAVA_USERDIR)/lava.h"; \
		for so in $(LAVA_SOS); do \
			rm -f "$(LAVA_USERDIR)/$$(basename $$so)"; \
		done; \
		rmdir "$(LAVA_USERDIR)" 2>/dev/null || true; \
		printf "$(GREEN)✓ Módulos Lava desinstalados (usuario).$(RESET)\n"; \
	fi

# --- uninstall-all: binario + Lava ---
uninstall-all: uninstall uninstall-lava
	@printf "$(GREEN)✓ Desinstalación completa (binario + Lava).$(RESET)\n"

re:
	$(MAKE) clean
	$(MAKE)

rerelease:
	$(MAKE) clean
	$(MAKE) release
