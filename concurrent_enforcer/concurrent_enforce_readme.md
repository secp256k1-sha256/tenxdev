How many times have you seen a new deployment pipeline break production due to index creation? 

How many incidents have occurred because someone forgot to include the CONCURRENTLY keyword in CREATE INDEX or REINDEX operations? 

The concurrent_enforcer extension helps you avoid lock-related issues on critical production databases by implementing stricter control. It ensures that all index creation and reindexing operations use the CONCURRENTLY keyword, safeguarding your deployments and minimizing downtime.

The check reads the parsed statement, so CONCURRENTLY in a comment does not count and REINDEX (CONCURRENTLY false) is rejected. Indexes created implicitly by CREATE TABLE (PRIMARY KEY, UNIQUE) are exempt. Temporary and unlogged tables are exempt too.

Demo
![Screenshot 2024-11-16 132408](https://github.com/user-attachments/assets/7e7d57ae-724c-4f20-a446-d66e061fd0eb)





Pre-requisite
```
***Install PostgreSQL and Development Tools, in case it's missing.
sudo apt update
sudo apt install -y postgresql-17 postgresql-server-dev-17 build-essential
***Supported: PostgreSQL 17, 18 and 19. Replace 17 with your major version.
```

Installation
```
***Download and Go to the Extension Directory
mkdir concurrent_enforcer
cd concurrent_enforcer

***Make and Install the Extension
sudo make
sudo make install
***With several PostgreSQL versions installed, pick one explicitly and rebuild per major version:
***sudo make clean && sudo make PG_CONFIG=/usr/lib/postgresql/19/bin/pg_config install

***Add to shared_preload_libraries
alter system set shared_preload_libraries=concurrent_enforcer;
***This replaces the current value. To keep libraries that are already preloaded, list them all:
***alter system set shared_preload_libraries = 'pg_stat_statements', 'concurrent_enforcer';

***Restart PostgreSQL service and create your new extension.
sudo systemctl restart postgresql.service
sudo -u postgres psql -c "CREATE EXTENSION concurrent_enforcer;"
```
