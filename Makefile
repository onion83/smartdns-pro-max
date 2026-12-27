# Copyright (C) 2018-2025 Ruilin Peng (Nick) <pymumu@gmail.com>.
#
# smartdns is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# smartdns is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>.

.DEFAULT_GOAL := all
PKG_CONFIG := pkg-config
DESTDIR :=
PREFIX := /usr
SBINDIR := $(PREFIX)/sbin
SLIBDIR := $(PREFIX)/lib
SYSCONFDIR := /etc
RUNSTATEDIR := /run
SYSTEMDSYSTEMUNITDIR := $(shell ${PKG_CONFIG} --variable=systemdsystemunitdir systemd 2>/dev/null)
SMARTDNS_SYSTEMD = systemd/smartdns.service

# Custom dependency prefix (for OpenSSL, CURL built from source).
# Set to /opt by default; override with: make LOCAL_DEPS_PREFIX=/your/path
LOCAL_DEPS_PREFIX ?= /opt

# Whether to allow falling back to system libraries (apk/apt/dnf installed).
# Set to 0 to NEVER use system libraries; set to 1 to allow fallback.
# When LOCAL_DEPS_PREFIX is set and libraries are found there, system libs are NOT used regardless.
USE_SYSTEM_LIBS ?= 0

export LOCAL_DEPS_PREFIX
export USE_SYSTEM_LIBS
LOCAL_GEOSITE_INSTALL ?= $(CURDIR)/third_party/geosite/install
export LOCAL_GEOSITE_INSTALL GEOSITE_COMMIT GEOSITE_SOURCE_DIR

ifneq ($(strip $(DESTDIR)),)
$(shell mkdir -p $(DESTDIR) -m 0755)
override DESTDIR := $(realpath $(DESTDIR))
endif

PLUGINS := 
WITH_UI ?= 0
WITH_GEOSITE_DB ?= auto
GEOSITE_LINK ?= static
ifneq ($(filter $(GEOSITE_LINK),static dynamic),$(GEOSITE_LINK))
$(error GEOSITE_LINK must be static or dynamic)
endif
ifeq ($(WITH_GEOSITE_DB),auto)
GEOSITE_ENABLED := $(shell $(PKG_CONFIG) --atleast-version=10.42 libpcre2-8 && echo 1 || echo 0)
else
GEOSITE_ENABLED := $(WITH_GEOSITE_DB)
endif
ifeq ($(GEOSITE_ENABLED),1)
GEOSITE_TARGET := geosite-lib
GEOSITE_SRC_MODE := $(GEOSITE_LINK)
else
GEOSITE_SRC_MODE := none
endif
.PHONY: geosite-lib
geosite-lib:
	sh third_party/build_geosite.sh $(GEOSITE_LINK)
ifeq ($(GEOSITE_LINK),dynamic)
	install -m755 $(LOCAL_GEOSITE_INSTALL)/lib/libgeosite.so src/libgeosite.so
endif

WITH_DHCP ?= 0

ifeq ($(WITH_UI), 1)
PLUGINS += plugin/smartdns-ui
endif

ifeq ($(WITH_DHCP), 1)
PLUGINS += plugin/dhcp_server
endif

define PLUGINS_TARGETS
    set -e; $(foreach plugin,$(PLUGINS),$(MAKE) $(MFLAGS) DESTDIR=$(DESTDIR) -C $(plugin) $(1);)
endef

.PHONY: all clean install help SMARTDNS_BIN 
all: SMARTDNS_BIN 

SMARTDNS_BIN: $(SMARTDNS_SYSTEMD) $(GEOSITE_TARGET)
	$(MAKE) $(MFLAGS) -C src GEOSITE_LINK=$(GEOSITE_SRC_MODE) all
	$(call PLUGINS_TARGETS, all)

$(SMARTDNS_SYSTEMD): systemd/smartdns.service.in
	cp $< $@
	sed -i 's|@SBINDIR@|$(SBINDIR)|' $@
	sed -i 's|@SYSCONFDIR@|$(SYSCONFDIR)|' $@
	sed -i 's|@RUNSTATEDIR@|$(RUNSTATEDIR)|' $@

help:
	@echo "Options:"
	@echo "  WITH_GEOSITE_DB=auto|1|0: Build optional libgeosite (PCRE2 >=10.42)"
	@echo "  GEOSITE_LINK=static|dynamic: Fetch pinned libgeosite, then link statically (default) or load libgeosite.so"
	@echo "  WITH_UI=1: Build with smartdns-ui plugin" 
	@echo "  WITH_DHCP=1: Build with DHCP server plugin"
	@echo "  WITH_ZLIB=auto|1|0: Auto-detect, force enable, or disable zlib support"
	@echo "  OPTIMIZE_SIZE=1: Optimize size of the smartdns-ui plugin (only for smartdns-ui)"
	@echo "  DESTDIR: Specify the installation directory prefix"

clean:
	$(MAKE) $(MFLAGS) -C src clean  
	$(RM) $(SMARTDNS_SYSTEMD)
	$(call PLUGINS_TARGETS, clean)

install: SMARTDNS_BIN 
	install -v -m 0640 -D -t $(DESTDIR)$(SYSCONFDIR)/default etc/default/smartdns
	install -v -m 0755 -D -t $(DESTDIR)$(SYSCONFDIR)/init.d etc/init.d/smartdns
	install -v -m 0640 -D -t $(DESTDIR)$(SYSCONFDIR)/smartdns etc/smartdns/smartdns.conf
	install -v -m 0755 -D -t $(DESTDIR)$(SBINDIR) src/smartdns
ifeq ($(GEOSITE_SRC_MODE),dynamic)
	install -v -m 0755 -D -t $(DESTDIR)$(SLIBDIR) src/libgeosite.so
endif
	install -v -m 0644 -D -t $(DESTDIR)$(SYSTEMDSYSTEMUNITDIR) systemd/smartdns.service
	$(call PLUGINS_TARGETS, install)
