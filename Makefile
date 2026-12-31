# SPDX-License-Identifier: AGPL-3.0-or-later
# moode-lvgl — a native LVGL front end for moOde (radio subset)
#
#   make build   — configure + build (SDL2 on macOS/Linux desktops, FB on the Pi)
#   make run     — build and run against $(MOODE_URL)
#   make fonts   — regenerate src/font_*.c (needs npx; lv_font_conv@1.5.3)
#   make clean

UNAME_M   := $(shell uname -m)
UNAME_S   := $(shell uname -s)
ifeq ($(UNAME_S)-$(UNAME_M),Linux-aarch64)
  BACKEND ?= FB
else
  BACKEND ?= SDL2
endif
BUILD_DIR ?= build-$(shell echo $(BACKEND) | tr A-Z a-z)

# Your setup (player, jump host, docker context): .env, not in git.
# See .env.example.
-include .env
MOODE_URL ?= http://localhost:18080

.PHONY: build run fonts clean tunnel pi-build deploy dist

build:
	cmake -S . -B $(BUILD_DIR) -DMOODE_BACKEND=$(BACKEND) -DCMAKE_BUILD_TYPE=RelWithDebInfo
	cmake --build $(BUILD_DIR) -j

run: build
	$(BUILD_DIR)/moode-lvgl --url $(MOODE_URL)

# Forward moode's web server to localhost:18080 (through JUMP if set).
PLAYER    ?= pi@moode.local
JUMP      ?=
SSH_JUMP   = $(if $(JUMP),-J $(JUMP))
tunnel:
	ssh -f -N -o ExitOnForwardFailure=yes -L 18080:localhost:80 $(SSH_JUMP) $(PLAYER)

# ---------------------------------------------------------------------------
# The Pi binary (FB backend), built in Docker (DOCKER_BUILD_CONTEXT): Debian
# trixie arm64 like moOde 10, so it runs there as is.
# Output: build-pi/moode-lvgl. `make deploy` installs it (deploy/README.md).
# ---------------------------------------------------------------------------
DOCKER_BUILD_CONTEXT ?= default
BUILD_IMAGE ?= moode-lvgl-build:trixie

pi-build:
	docker --context $(DOCKER_BUILD_CONTEXT) build -q -t $(BUILD_IMAGE) -f docker/Dockerfile.build docker
	docker --context $(DOCKER_BUILD_CONTEXT) run --rm --platform linux/arm64 \
		-u $$(id -u):$$(id -g) -v "$(CURDIR)":/src $(BUILD_IMAGE) \
		sh -c 'cmake -S . -B build-pi -DMOODE_BACKEND=FB -DCMAKE_BUILD_TYPE=Release && cmake --build build-pi -j4'

deploy: pi-build
	PLAYER="$(PLAYER)" JUMP="$(JUMP)" ./deploy/deploy.sh

# The release tarball (binary + install files) and its checksum, in dist/.
# Packed in the build container, so it's the same from a Mac and from CI.
VERSION   ?= $(shell git describe --tags --always --dirty)
DIST_NAME  = moode-lvgl-$(VERSION)-arm64
DIST_FILES = LICENSE build-pi/moode-lvgl deploy/install.sh deploy/moode-lvgl-mode \
	deploy/moode-lvgl.service deploy/localdisplay-lvgl.conf
dist: pi-build
	mkdir -p dist
	docker --context $(DOCKER_BUILD_CONTEXT) run --rm --platform linux/arm64 \
		-u $$(id -u):$$(id -g) -v "$(CURDIR)":/src $(BUILD_IMAGE) \
		sh -ec 'tar --transform "s,^.*/,," --transform "s,^,$(DIST_NAME)/," \
			--owner=root:0 --group=root:0 --mode=u=rwX,go=rX \
			-czf "dist/$(DIST_NAME).tar.gz" $(DIST_FILES); \
			cd dist; sha256sum "$(DIST_NAME).tar.gz" > "$(DIST_NAME).tar.gz.sha256"'

# ---------------------------------------------------------------------------
# Fonts. Text: Didact Gothic (body) and M PLUS Rounded 1c ExtraBold (titles),
# Latin + Greek, DejaVu Sans for the glyphs Didact lacks; icons: FontAwesome
# merged into every size, so LV_SYMBOL_* and the extra ICON_* work everywhere.
# ---------------------------------------------------------------------------
FONT_RANGE := 0x20-0x7F,0xA0-0xFF,0x0100-0x017F,0x0370-0x03FF,0x2010-0x2027,0x2030,0x2039-0x203A,0x20AC
FONT_FILL  := 0x132-0x133,0x149,0x17F,0x370-0x373,0x376-0x377,0x37B-0x37D,0x3D0-0x3D6,0x3D8-0x3FF,0x2010-0x2012,0x2015-0x2017,0x201B,0x201F,0x2024-0x2025,0x2027
DEJAVU     := lib/lvgl/scripts/built_in_font/DejaVuSans.ttf
AWESOME    := lib/lvgl/scripts/built_in_font/FontAwesome5-Solid+Brands+Regular.woff
# play pause stop prev next vol-off vol-down vol-up music list star heart
# clock-rotate refresh xmark chevron-down tower-broadcast wifi warning
ICONS      := 0xF04B,0xF04C,0xF04D,0xF048,0xF051,0xF026,0xF027,0xF028,0xF001,0xF00B,0xF005,0xF004,0xF1DA,0xF021,0xF00D,0xF078,0xF519,0xF1EB,0xF071
FONT_CONV  := npx -y lv_font_conv@1.5.3 --bpp 4 --format lvgl --no-compress --no-prefilter --force-fast-kern-format

fonts:
	@for s in 16 18 22 28; do \
		$(FONT_CONV) --size $$s --font fonts/DidactGothic-Regular.ttf -r $(FONT_RANGE) \
			--font $(DEJAVU) -r $(FONT_FILL) --font $(AWESOME) -r $(ICONS) \
			--lv-font-name font_body_$$s -o src/font_body_$$s.c || exit 1; \
	done
	@for s in 22 34; do \
		$(FONT_CONV) --size $$s --font fonts/MPLUSRounded1c-ExtraBold-latin-greek.ttf -r $(FONT_RANGE) \
			--font $(DEJAVU) -r $(FONT_FILL) \
			--lv-font-name font_title_$$s -o src/font_title_$$s.c || exit 1; \
	done
	$(FONT_CONV) --size 40 --font $(AWESOME) -r $(ICONS) --lv-font-name font_icon_40 -o src/font_icon_40.c
	@echo "fonts: src/font_body_{16,18,22,28}.c src/font_title_{22,34}.c src/font_icon_40.c"

clean:
	rm -rf build-sdl2 build-fb
