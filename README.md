# TenxDev: Assistant for Stress-Free Development on PostgreSQL
TenxDev is a PostgreSQL extension designed to simplify and enhance the development experience, providing automated assistance and insights to developers for efficient database management and development tasks. Whether you're working on queries, schema changes, or handling stress testing, TenxDev has your back.

```bash
FK Hunter: Prevents unindexed foreign keys, sparing teams from performance disasters.
Safe Delete Shield: Intercepts DELETEs without WHERE clauses to protect data from accidental full-table wipes.
Concurrent Enforcer: Ensures production indexes are always built concurrently, sidestepping costly locking issues.
Full Scan Police: Generates a daily HTML report highlighting the top 10 large tables with sequential scans.
```

Temporary and unlogged tables

FK Hunter, Safe Delete Shield and Concurrent Enforcer do not restrict temporary (TEMP / TEMPORARY) or unlogged tables, since their data is volatile by design. Full Scan Police never reports temporary tables; unlogged tables are still reported.

Supported PostgreSQL versions: 17, 18 and 19.

License
This project is licensed under the MIT License.
