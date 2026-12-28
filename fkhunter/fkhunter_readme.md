DEMO (On Ubuntu)

https://github.com/user-attachments/assets/e0c66961-7a1a-4675-83e8-341ec141dd5e



Ideal use case would be in non-production environment to prevent developers from creating schema with unindexed foreign key. It's perfect to be installed on a CI/CD server via seperate script so extension itself does not go on production but prevents unindexed foreign key's from going freely on Prod.



What counts as an indexed foreign key
- The check is done on the exact table the foreign key is added to (schema-aware, quoted names included).
- The index must be valid, not partial, not an expression index, and its leading key columns must be exactly the foreign key columns, in any order. For FK (a, b), an index on (b, a, extra) qualifies; (a), (a, extra, b) and (a) INCLUDE (b) do not.
- For a partitioned table the index must exist on the partitioned parent.
- Temporary and unlogged tables are exempt from all checks.
- A column-level REFERENCES clause (in CREATE TABLE or ALTER TABLE ... ADD COLUMN) is accepted when the same statement gives the column an index, for example UNIQUE. A table-level FOREIGN KEY inside CREATE TABLE is still rejected.


Pre-requisite 
```
***Install PostgreSQL and Development Tools, initdb, start Postgres and check pg_config is correct ***
sudo apt update
sudo apt install -y postgresql-17 postgresql-server-dev-17 build-essential
***Supported: PostgreSQL 17, 18 and 19. Replace 17 with your major version***
```

Installation
```
***Git clone code and Go to the Extension Directory***
cd fkhunter

***Make and Install the Extension***
sudo make
sudo make install
***With several PostgreSQL versions installed, pick one explicitly and rebuild per major version***
***sudo make clean && sudo make PG_CONFIG=/usr/lib/postgresql/19/bin/pg_config install***

***Add to shared_preload_libraries***
alter system set shared_preload_libraries=fkhunter;
***This replaces the current value. To keep libraries that are already preloaded, list them all***
***alter system set shared_preload_libraries = 'pg_stat_statements', 'fkhunter';***

***Restart PostgreSQL service and create your new extension***
sudo systemctl restart postgresql.service
sudo -u postgres psql -c "CREATE EXTENSION fkhunter;"
```

***Works as expected on Rocky Linux 9.5 (Blue Onyx)***

![success2_rockylinux_pg17](https://github.com/user-attachments/assets/72468643-329b-46b3-bbd6-bc0075c90ca1)

![success3_rockylinux_pg17](https://github.com/user-attachments/assets/15219828-6c75-475a-9db4-901c5ac498a1)

![success4_rockylinux_pg17](https://github.com/user-attachments/assets/f2157111-f4d4-4ecd-8351-729e637e39e1)
