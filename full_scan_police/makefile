# Makefile for full_scan_police extension (SQL only)
EXTENSION = full_scan_police
DATA = full_scan_police--1.0.sql full_scan_police--1.1.sql \
       full_scan_police--1.0--1.1.sql

PG_CONFIG = pg_config
PGXS := $(shell $(PG_CONFIG) --pgxs)
include $(PGXS)
