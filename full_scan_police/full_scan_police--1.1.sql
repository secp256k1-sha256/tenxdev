-- full_scan_police--1.1.sql

\echo Use "CREATE EXTENSION full_scan_police" to load this file. \quit

-- Create the table for hourly offenders (latest state per table)
CREATE TABLE full_scan_police.hourly_stats (
    recorded_at TIMESTAMP DEFAULT now(),
    table_name TEXT UNIQUE,
    table_size NUMERIC,
    seq_scans BIGINT,
    total_time NUMERIC,
    total_executions BIGINT,
    mean_time NUMERIC,
    logical_io NUMERIC,
    offending_query TEXT
);

-- Create the table for daily reports
CREATE TABLE full_scan_police.daily_reports (
    report_date DATE PRIMARY KEY,
    report_content TEXT -- Store the HTML content
);

-- Per-day samples for the daily report (one row per table and day)
CREATE TABLE full_scan_police.day_samples (
    sample_day DATE NOT NULL,
    relid OID NOT NULL,
    LIKE full_scan_police.hourly_stats INCLUDING DEFAULTS,
    PRIMARY KEY (sample_day, relid)
);

-- Escape text for use inside an HTML element
CREATE OR REPLACE FUNCTION full_scan_police.html_escape(p_value TEXT) RETURNS TEXT AS $$
    SELECT replace(replace(replace(coalesce(p_value, ''), '&', '&amp;'), '<', '&lt;'), '>', '&gt;');
$$ LANGUAGE sql IMMUTABLE SET search_path = pg_catalog, pg_temp;

-- Top 10 full table scans for large tables (at least 1% of database size), excluding system tables and schemas.
-- With p_day set, only tables whose last sequential scan happened on that day (in time zone p_tz).
-- Each table is paired with at most one possible matching query from pg_stat_statements.
CREATE OR REPLACE FUNCTION full_scan_police.top_offenders(p_tz TEXT, p_day DATE DEFAULT NULL)
RETURNS TABLE (
    relid OID,
    table_name TEXT,
    table_size NUMERIC,
    seq_scans BIGINT,
    total_time NUMERIC,
    total_executions BIGINT,
    mean_time NUMERIC,
    logical_io NUMERIC,
    offending_query TEXT
) AS $$
    SELECT
        t.relid,
        format('%I.%I', t.nspname, t.relname),
        t.table_size,
        t.seq_scan,
        q.total_time,
        q.total_executions,
        q.mean_time,
        q.logical_io,
        q.query
    FROM (
        SELECT
            c.oid AS relid,
            n.nspname,
            c.relname,
            pg_total_relation_size(c.oid)::numeric AS table_size,
            s.seq_scan,
            -- Same table name in another schema: only a schema-qualified match is unambiguous
            EXISTS (SELECT 1 FROM pg_class c2
                    WHERE c2.relname = c.relname AND c2.oid <> c.oid
                      AND c2.relkind IN ('r', 'p', 'm')) AS duplicate_name
        FROM pg_class c
        JOIN pg_stat_all_tables s ON c.oid = s.relid
        JOIN pg_namespace n ON c.relnamespace = n.oid
        WHERE pg_total_relation_size(c.oid) >= (SELECT pg_database_size(current_database())) * 0.01
          AND s.seq_scan > 0
          AND n.nspname NOT IN ('pg_catalog', 'information_schema', 'pg_toast')
          AND n.nspname NOT LIKE 'pg_temp%'
          AND n.nspname NOT LIKE 'pg_toast_temp%'
          AND c.relname NOT LIKE 'pg_%'
          AND (p_day IS NULL OR (s.last_seq_scan AT TIME ZONE p_tz)::date = p_day)
        ORDER BY s.seq_scan DESC, c.oid
        LIMIT 10
    ) t
    LEFT JOIN LATERAL (
        -- A text match only; pg_stat_statements has no link from a statement to the tables it scanned
        SELECT
            ss.query,
            ss.total_exec_time::numeric AS total_time,
            ss.calls AS total_executions,
            ss.mean_exec_time::numeric AS mean_time,
            ss.shared_blks_hit::numeric AS logical_io
        FROM @extschema:pg_stat_statements@.pg_stat_statements ss
        WHERE ss.dbid = (SELECT d.oid FROM pg_database d WHERE d.datname = current_database())
          AND ss.query IS NOT NULL
          AND ss.query <> '<insufficient privilege>'
          AND CASE WHEN t.duplicate_name
                   THEN strpos(ss.query, t.nspname || '.' || t.relname) > 0
                     OR strpos(ss.query, format('%I.%I', t.nspname, t.relname)) > 0
                   ELSE strpos(ss.query, t.relname) > 0
              END
        ORDER BY ss.mean_exec_time DESC
        LIMIT 1
    ) q ON true
    ORDER BY t.seq_scan DESC, t.relid;
$$ LANGUAGE sql SET search_path = pg_catalog, pg_temp;

-- Function to collect top offenders
CREATE OR REPLACE FUNCTION full_scan_police.collect_offenders() RETURNS VOID AS $$
DECLARE
    v_tz TEXT := coalesce(current_setting('cron.timezone', true), 'GMT');
    v_local TIMESTAMP := statement_timestamp() AT TIME ZONE v_tz;
BEGIN
    -- Latest state per table
    INSERT INTO full_scan_police.hourly_stats AS h (
        table_name, table_size, seq_scans, total_time, total_executions,
        mean_time, logical_io, offending_query, recorded_at
    )
    SELECT
        o.table_name, o.table_size, o.seq_scans, o.total_time, o.total_executions,
        o.mean_time, o.logical_io, o.offending_query, v_local
    FROM full_scan_police.top_offenders(v_tz) o
    ON CONFLICT (table_name) DO UPDATE
    SET
        recorded_at = EXCLUDED.recorded_at,
        table_size = EXCLUDED.table_size,
        seq_scans = EXCLUDED.seq_scans,
        total_time = EXCLUDED.total_time,
        total_executions = EXCLUDED.total_executions,
        mean_time = EXCLUDED.mean_time,
        logical_io = EXCLUDED.logical_io,
        offending_query = EXCLUDED.offending_query
    WHERE (h.seq_scans IS DISTINCT FROM EXCLUDED.seq_scans
       OR h.total_time IS DISTINCT FROM EXCLUDED.total_time
       OR h.total_executions IS DISTINCT FROM EXCLUDED.total_executions
       OR h.logical_io IS DISTINCT FROM EXCLUDED.logical_io
       OR h.offending_query IS DISTINCT FROM EXCLUDED.offending_query);

    -- Sample of the current day, read by the daily report after midnight
    INSERT INTO full_scan_police.day_samples (
        sample_day, relid, table_name, table_size, seq_scans, total_time,
        total_executions, mean_time, logical_io, offending_query, recorded_at
    )
    SELECT
        v_local::date, o.relid, o.table_name, o.table_size, o.seq_scans, o.total_time,
        o.total_executions, o.mean_time, o.logical_io, o.offending_query, v_local
    FROM full_scan_police.top_offenders(v_tz, v_local::date) o
    ON CONFLICT (sample_day, relid) DO UPDATE
    SET
        recorded_at = EXCLUDED.recorded_at,
        table_name = EXCLUDED.table_name,
        table_size = EXCLUDED.table_size,
        seq_scans = EXCLUDED.seq_scans,
        total_time = EXCLUDED.total_time,
        total_executions = EXCLUDED.total_executions,
        mean_time = EXCLUDED.mean_time,
        logical_io = EXCLUDED.logical_io,
        offending_query = EXCLUDED.offending_query;
END;
$$ LANGUAGE plpgsql SET search_path = pg_catalog, pg_temp;

-- Function to generate daily HTML report for the day that has just ended
CREATE OR REPLACE FUNCTION full_scan_police.generate_daily_report() RETURNS VOID AS $$
DECLARE
    v_tz TEXT := coalesce(current_setting('cron.timezone', true), 'GMT');
    v_local TIMESTAMP := statement_timestamp() AT TIME ZONE v_tz;
    v_report_date DATE := v_local::date - 1;
    v_rows INT := 0;
    report_content TEXT := '<html><head><title>Daily Offenders Report</title></head><body><h1>Daily Offenders</h1><table border="1"><tr><th>Time</th><th>Table</th><th>Size (bytes)</th><th>Seq Scans (cumulative)</th><th>Total Time (cumulative)</th><th>Executions (cumulative)</th><th>Mean Time</th><th>Logical IO (cumulative)</th><th>Query (possible match)</th></tr>';
    offender RECORD;
BEGIN
    FOR offender IN
        SELECT * FROM full_scan_police.day_samples
        WHERE sample_day = v_report_date
        ORDER BY seq_scans DESC, relid
        LIMIT 10
    LOOP
        v_rows := v_rows + 1;
        report_content := report_content || format(
            '<tr><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td><td>%s</td></tr>',
            offender.recorded_at, full_scan_police.html_escape(offender.table_name), offender.table_size, offender.seq_scans,
            offender.total_time, offender.total_executions, offender.mean_time, offender.logical_io,
            full_scan_police.html_escape(offender.offending_query)
        );
    END LOOP;

    report_content := report_content || '</table></body></html>';

    -- Do not replace an existing report when there are no samples for that day
    INSERT INTO full_scan_police.daily_reports AS r (report_date, report_content)
    VALUES (v_report_date, report_content)
    ON CONFLICT (report_date) DO UPDATE
    SET report_content = EXCLUDED.report_content
    WHERE v_rows > 0;

    -- Samples of the reported day are kept for reruns; older ones go once their report exists
    DELETE FROM full_scan_police.day_samples d
    WHERE d.sample_day < v_report_date
      AND EXISTS (SELECT 1 FROM full_scan_police.daily_reports r WHERE r.report_date = d.sample_day);
END;
$$ LANGUAGE plpgsql SET search_path = pg_catalog, pg_temp;

-- Utility functions to stop or drop hourly jobs (only this role's job for this database)
CREATE OR REPLACE FUNCTION full_scan_police.drop_collection_job() RETURNS VOID AS $$
DECLARE
    v_jobid BIGINT;
BEGIN
    SELECT j.jobid INTO v_jobid
    FROM cron.job j
    WHERE j.jobname = 'collect_offenders'
      AND j.username = current_user
      AND j.database = current_database()
      AND j.command = 'select full_scan_police.collect_offenders();';

    IF v_jobid IS NULL THEN
        RAISE EXCEPTION 'full_scan_police job "collect_offenders" not found for role % in database %', current_user, current_database();
    END IF;

    PERFORM cron.unschedule(v_jobid);
END;
$$ LANGUAGE plpgsql SET search_path = pg_catalog, pg_temp;

CREATE OR REPLACE FUNCTION full_scan_police.drop_daily_job() RETURNS VOID AS $$
DECLARE
    v_jobid BIGINT;
BEGIN
    SELECT j.jobid INTO v_jobid
    FROM cron.job j
    WHERE j.jobname = 'generate_daily'
      AND j.username = current_user
      AND j.database = current_database()
      AND j.command = 'select full_scan_police.generate_daily_report();';

    IF v_jobid IS NULL THEN
        RAISE EXCEPTION 'full_scan_police job "generate_daily" not found for role % in database %', current_user, current_database();
    END IF;

    PERFORM cron.unschedule(v_jobid);
END;
$$ LANGUAGE plpgsql SET search_path = pg_catalog, pg_temp;

-- Schedule the hourly collection and the midnight report using pg_cron
DO $$
DECLARE
    v_collect BIGINT;
    v_daily BIGINT;
BEGIN
    -- Never take over a job of the same name that is not ours
    IF EXISTS (
        SELECT 1 FROM cron.job j
        WHERE j.username = current_user
          AND ((j.jobname = 'collect_offenders'
                AND (j.command <> 'select full_scan_police.collect_offenders();' OR j.database <> current_database()))
            OR (j.jobname = 'generate_daily'
                AND (j.command <> 'select full_scan_police.generate_daily_report();' OR j.database <> current_database())))
    ) THEN
        RAISE EXCEPTION 'a pg_cron job named "collect_offenders" or "generate_daily" already exists for role % and does not belong to full_scan_police', current_user
            USING HINT = 'Rename or unschedule that job, then create the extension again.';
    END IF;

    v_collect := cron.schedule('collect_offenders', '0 * * * *', 'select full_scan_police.collect_offenders();');
    v_daily := cron.schedule('generate_daily', '0 0 * * *', 'select full_scan_police.generate_daily_report();');

    -- Connect over the local socket; touch only the two jobs just scheduled
    UPDATE cron.job SET nodename = ''
    WHERE jobid IN (v_collect, v_daily)
      AND username = current_user
      AND database = current_database();
END;
$$;
