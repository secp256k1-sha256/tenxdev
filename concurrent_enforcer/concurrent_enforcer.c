#include "postgres.h"
#include "tcop/utility.h"
#include "commands/event_trigger.h"
#include "commands/defrem.h"
#include "catalog/namespace.h"
#include "catalog/pg_class.h"
#include "utils/lsyscache.h"
#include "parser/parse_node.h"
#include "utils/elog.h"
#include <ctype.h>
#include <string.h>

PG_MODULE_MAGIC;

/* Function declarations */
void _PG_init(void);
void _PG_fini(void);

static ProcessUtility_hook_type prev_ProcessUtility = NULL;

static void enforce_concurrent_indexes(
    PlannedStmt *pstmt,
    const char *queryString,
    bool readOnlyTree,
    ProcessUtilityContext context,
    ParamListInfo params,
    QueryEnvironment *queryEnv,
    DestReceiver *dest,
    QueryCompletion *completion);

static bool requests_concurrency(Node *stmt);
static bool targets_volatile_relation(Node *stmt);
static bool is_index_operation(PlannedStmt *pstmt);
static bool is_table_creation_context(ProcessUtilityContext context);

/* Module initialization */
void _PG_init(void)
{
    prev_ProcessUtility = ProcessUtility_hook;
    ProcessUtility_hook = enforce_concurrent_indexes;
}

void _PG_fini(void)
{
    ProcessUtility_hook = prev_ProcessUtility;
}

/* Check the parse tree (not the query text) for a concurrent index build */
static bool requests_concurrency(Node *stmt)
{
    bool concurrent = false;
    ListCell *lc;

    if (IsA(stmt, IndexStmt))
        return ((IndexStmt *) stmt)->concurrent;

    Assert(IsA(stmt, ReindexStmt));

    /* Last option wins, as in ExecReindex() */
    foreach(lc, ((ReindexStmt *) stmt)->params)
    {
        DefElem *opt = (DefElem *) lfirst(lc);

        if (strcmp(opt->defname, "concurrently") == 0)
            concurrent = defGetBoolean(opt);
    }
    return concurrent;
}

/* Temporary and unlogged tables are exempt */
static bool targets_volatile_relation(Node *stmt)
{
    RangeVar *rv;
    Oid relid;

    if (IsA(stmt, IndexStmt))
        rv = ((IndexStmt *) stmt)->relation;
    else
    {
        ReindexStmt *reindex = (ReindexStmt *) stmt;

        /* REINDEX SCHEMA on this session's own temporary schema */
        if (reindex->kind == REINDEX_OBJECT_SCHEMA)
            return reindex->name != NULL &&
                   isTempNamespace(get_namespace_oid(reindex->name, true));

        rv = reindex->relation;
    }

    /* REINDEX DATABASE / SYSTEM name no single relation */
    if (rv == NULL)
        return false;

    relid = RangeVarGetRelid(rv, NoLock, true);
    return OidIsValid(relid) && get_rel_persistence(relid) != RELPERSISTENCE_PERMANENT;
}

/* Utility function to check if the statement is for index creation or reindexing */
static bool is_index_operation(PlannedStmt *pstmt)
{
    if (pstmt->commandType == CMD_UTILITY)
    {
        Node *parsetree = pstmt->utilityStmt;

        /* Check for CREATE INDEX statements */
        if (IsA(parsetree, IndexStmt))
        {
            return true; /* Index creation */
        }

        /* Check for REINDEX statements */
        if (IsA(parsetree, ReindexStmt))
        {
            return true; /* Reindexing */
        }
    }
    return false;
}

/* Utility function to check if we are in the context of a CREATE TABLE statement */
static bool is_table_creation_context(ProcessUtilityContext context)
{
    /* ProcessUtilityContext indicates whether we're inside a table creation process */
    return context == PROCESS_UTILITY_SUBCOMMAND;
}

/* Enforce concurrent indexes */
static void enforce_concurrent_indexes(
    PlannedStmt *pstmt,
    const char *queryString,
    bool readOnlyTree,
    ProcessUtilityContext context,
    ParamListInfo params,
    QueryEnvironment *queryEnv,
    DestReceiver *dest,
    QueryCompletion *completion)
{
    /* Skip enforcement if we're inside a table creation context */
    if (is_table_creation_context(context))
    {
        if (prev_ProcessUtility)
            prev_ProcessUtility(pstmt, queryString, readOnlyTree, context, params, queryEnv, dest, completion);
        else
            standard_ProcessUtility(pstmt, queryString, readOnlyTree, context, params, queryEnv, dest, completion);
        return;
    }

    /* Apply enforcement only for explicit index creation or reindexing */
    if (is_index_operation(pstmt))
    {
        /* Check for CONCURRENTLY in the parsed statement */
        if (!requests_concurrency(pstmt->utilityStmt) &&
            !targets_volatile_relation(pstmt->utilityStmt))
        {
            ereport(ERROR,
                    (errcode(ERRCODE_FEATURE_NOT_SUPPORTED),
                     errmsg("All index creation and reindexing operations must use the CONCURRENTLY keyword")));
        }
    }

    /* Pass control to the next ProcessUtility hook */
    if (prev_ProcessUtility)
        prev_ProcessUtility(pstmt, queryString, readOnlyTree, context, params, queryEnv, dest, completion);
    else
        standard_ProcessUtility(pstmt, queryString, readOnlyTree, context, params, queryEnv, dest, completion);
}
