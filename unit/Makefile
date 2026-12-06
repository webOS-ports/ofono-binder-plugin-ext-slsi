# -*- Mode: makefile-gmake -*-
#
# Unit tests: everything but the plugin glue and the HIDL transport, built
# against a fake rild (fake_transport.c) and run.
#
#   make            build and run all the tests
#   make <test>     build and run one, e.g. make test_ims_call
#   make clean
#

.PHONY: all test clean $(TESTS)

TESTS = \
  test_radio_ext \
  test_ims_msg \
  test_ims \
  test_ims_sms \
  test_ims_call

SRC = \
  slsi_call_msg.c \
  slsi_ims.c \
  slsi_ims_call.c \
  slsi_ims_msg.c \
  slsi_ims_sms.c \
  slsi_msg.c \
  slsi_radio_ext.c \
  slsi_sms_msg.c \
  slsi_wifi.c

PKGS = libofonobinderpluginext libglibutil gio-2.0 gobject-2.0 glib-2.0
CC ?= gcc
CFLAGS = -g -O1 -Wall -Wextra -Werror -Wno-unused-parameter \
  -Wno-missing-field-initializers -DOFONO_API_SUBJECT_TO_CHANGE \
  -I../src -I. $(shell pkg-config --cflags $(PKGS))
LIBS = $(shell pkg-config --libs $(PKGS))

BUILD_DIR = build
COMMON = $(SRC:%.c=../src/%.c) fake_transport.c fake_prop.c

all: $(TESTS)

test: all

$(BUILD_DIR):
	mkdir -p $@

$(BUILD_DIR)/%: %.c $(COMMON) | $(BUILD_DIR)
	$(CC) $(CFLAGS) -o $@ $< $(COMMON) $(LIBS)

$(TESTS): %: $(BUILD_DIR)/%
	$(BUILD_DIR)/$@

clean:
	rm -fr $(BUILD_DIR)
