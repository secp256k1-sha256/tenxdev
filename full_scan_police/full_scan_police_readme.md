Full Scan Police: Generates a daily HTML report highlighting the top 10 large tables with sequential scans, along with their correlated SQL queries.

Prerequisite
```bash
#Install PostgreSQL and Development Tools, in case it's missing.
sudo apt update
sudo apt install -y postgresql-17 postgresql-server-dev-17 build-essential
#Supported: PostgreSQL 17, 18 and 19. Replace 17 with your major version.

#pg_stat_statements must be installed in the same database.
#pg_cron must be installed and cron.database_name should be set to same database name (as the one where extension is needed) in postgres config file. 
#Both must be in shared_preload_libraries, and both extensions must exist in that database first:
#  CREATE EXTENSION pg_stat_statements;
#  CREATE EXTENSION pg_cron;
#If you also use concurrent_enforcer, create pg_cron before adding concurrent_enforcer to shared_preload_libraries.
```

Installation
```bash
#Download and Go to the Extension Directory
mkdir full_scan_police
cd full_scan_police

#Make and Install the Extension
sudo make install
#With several PostgreSQL versions installed: sudo make PG_CONFIG=/usr/lib/postgresql/19/bin/pg_config install

#Connect to the database and create extension
CREATE EXTENSION full_scan_police;

#Upgrade an existing 1.0 installation (reports and pg_cron jobs are kept, old hourly rows move to full_scan_police.hourly_stats_v10)
ALTER EXTENSION full_scan_police UPDATE TO '1.1';

```

HTML Report : Get report content from below query everyday (runs at midnight by default) and paste it in an html file.

The report generated at midnight covers the day that has just ended (in the pg_cron time zone, cron.timezone). Counters are cumulative since the last statistics reset. The query column is a possible match found by table name in pg_stat_statements, not proof of which statement scanned the table; it is empty when no unambiguous match exists.

```sql
select report_date,report_content
from full_scan_police.daily_reports;
```



![FSP_Screenshot](https://github.com/user-attachments/assets/b59eae86-4784-4f73-8906-31e61036105a)
