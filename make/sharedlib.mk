ifeq ($(OS),Windows_NT)
  WIN=1
endif

ifeq ($(WIN),1)
  SHAREDLIB_EXT:=dll
  SHAREDLIB_EXT_LINK_NAME := dll
  ifeq ($(MINGW),1)
    SHAREDLIB_IMPORT_EXT := dll.a
  endif
  LIBZSV_RUNTIME_FLAGS=
else
  UNAME_S := $(shell uname -s)
  LIBZSV_RUNTIME_FLAGS=
  ifeq ($(UNAME_S),Linux)
    SHAREDLIB_EXT_LINK_NAME := so
    LIBZSV_RUNTIME_FLAGS += -Wl,-rpath,'$$ORIGIN/../lib'
  endif
  ifeq ($(UNAME_S),Darwin)
    SHAREDLIB_EXT := dylib
    SHAREDLIB_EXT_LINK_NAME := dylib
    LIBZSV_RUNTIME_FLAGS += -Wl,-rpath,@loader_path/../lib
  endif
  # for test binaries outside the build tree's bin; goes before LIBZSV_RUNTIME_FLAGS so that
  # the built library is found ahead of an installed one
  ifneq ($(strip $(LIBZSV_BUILD_DIR)),)
    LIBZSV_BUILD_RPATH=-Wl,-rpath,${LIBZSV_BUILD_DIR}
  endif
  ifeq ($(UNAME_S),Linux)
    ifneq ($(strip $(VERSION)),)
      VERSION_CLEAN := $(word 1,$(subst -, ,$(VERSION)))
      VERSION_PARTS := $(subst ., ,$(VERSION_CLEAN))
      VERSION_MAJOR := $(word 1,$(VERSION_PARTS))
      VERSION_MINOR := $(word 2,$(VERSION_PARTS))
      VERSION_PATCH := $(word 3,$(VERSION_PARTS))
      SHAREDLIB_EXT := so.$(VERSION_MAJOR).$(VERSION_MINOR).$(VERSION_PATCH)
      SHAREDLIB_EXT_SO_NAME := so.$(VERSION_MAJOR)
    endif
  endif
  ifneq ($(strip $(LIBDIR)),)
    LIBZSV_RUNTIME_FLAGS += -Wl,-rpath,${LIBDIR}
  endif
endif
