#include "postgres.h"
#include "optimizer/planner.h" /* For planner_hook and Query */
#include "executor/spi.h"
#include "nodes/parsenodes.h"
#include "catalog/pg_class.h"
#include "parser/parsetree.h"
#include "utils/lsyscache.h"
#include "utils/elog.h"

PG_MODULE_MAGIC;

/* Function declarations */
void _PG_init(void);
void _PG_fini(void);

static planner_hook_type prev_planner_hook = NULL;

/* PG19 added ExplainState *es to the planner hook */
#if PG_VERSION_NUM >= 190000
#define SDS_ES_PARAM , ExplainState *es
#define SDS_ES_ARG , es
#else
#define SDS_ES_PARAM
#define SDS_ES_ARG
#endif

static PlannedStmt *safe_delete_shield_planner(Query *parse, const char *query_string, int cursorOptions, ParamListInfo boundParams SDS_ES_PARAM);

/* Module initialization */
void _PG_init(void)
{
    prev_planner_hook = planner_hook;
    planner_hook = safe_delete_shield_planner;
}

void _PG_fini(void)
{
    planner_hook = prev_planner_hook;
}

/* Temporary and unlogged tables are exempt: their data is volatile by design */
static bool deletes_from_volatile_table(const Query *q)
{
    RangeTblEntry *rte;

    if (q->resultRelation <= 0)
        return false;

    rte = rt_fetch(q->resultRelation, q->rtable);
    return rte->rtekind == RTE_RELATION &&
           get_rel_persistence(rte->relid) != RELPERSISTENCE_PERMANENT;
}

/* Reject a DELETE that has no WHERE clause */
static void check_delete(const Query *q)
{
    /* Intercept DELETE statements */
    if (q->commandType == CMD_DELETE)
    {
        /* Check if the WHERE clause is missing */
        if ((!q->jointree || !q->jointree->quals) && !deletes_from_volatile_table(q))
        {
            ereport(ERROR,
                    (errcode(ERRCODE_INSUFFICIENT_PRIVILEGE),
                     errmsg("Deleting the entire table is not allowed in this database. Please use a WHERE clause.")));
        }
    }
}

/* Planner hook to enforce WHERE clause on DELETE */
static PlannedStmt *safe_delete_shield_planner(Query *parse, const char *query_string, int cursorOptions, ParamListInfo boundParams SDS_ES_PARAM)
{
    ListCell *lc;

    check_delete(parse);

    /* Data-modifying CTEs are planned without another planner_hook call */
    foreach(lc, parse->cteList)
    {
        CommonTableExpr *cte = lfirst_node(CommonTableExpr, lc);

        if (cte->ctequery && IsA(cte->ctequery, Query))
            check_delete((Query *) cte->ctequery);
    }

    /* Call the previous planner hook or the standard planner */
    if (prev_planner_hook)
        return prev_planner_hook(parse, query_string, cursorOptions, boundParams SDS_ES_ARG);
    else
        return standard_planner(parse, query_string, cursorOptions, boundParams SDS_ES_ARG);
}
