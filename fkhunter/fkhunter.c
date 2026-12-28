#include "postgres.h"
#include "access/genam.h"
#include "access/table.h"
#include "access/xact.h"
#include "catalog/namespace.h"
#include "catalog/pg_class.h"
#include "catalog/pg_index.h"
#include "commands/tablecmds.h"
#include "nodes/parsenodes.h"
#include "tcop/utility.h"
#include "utils/elog.h"
#include "utils/lsyscache.h"
#include "utils/rel.h"
#include "utils/relcache.h"

PG_MODULE_MAGIC;

void _PG_init(void);
void _PG_fini(void);

static ProcessUtility_hook_type prev_ProcessUtility = NULL;

static bool fk_columns_have_index(Oid relid, List *colnames);
static bool is_fk_constraint(Node *node);
static bool column_def_has_fk(Node *node);
static void fkhunter_ProcessUtility(PlannedStmt *pstmt, const char *queryString,
                                   bool readOnlyTree,
                                   ProcessUtilityContext context, ParamListInfo params,
                                   QueryEnvironment *queryEnv, DestReceiver *dest,
                                   QueryCompletion *qc);

static bool is_fk_constraint(Node *node)
{
    return node != NULL && IsA(node, Constraint) &&
           ((Constraint *) node)->contype == CONSTR_FOREIGN;
}

/* True for a column definition that carries an inline REFERENCES clause */
static bool column_def_has_fk(Node *node)
{
    ListCell   *lc;

    if (node == NULL || !IsA(node, ColumnDef))
        return false;

    foreach(lc, ((ColumnDef *) node)->constraints)
    {
        if (is_fk_constraint((Node *) lfirst(lc)))
            return true;
    }
    return false;
}

static void fkhunter_ProcessUtility(PlannedStmt *pstmt, const char *queryString,
                                   bool readOnlyTree,
                                   ProcessUtilityContext context,
                                   ParamListInfo params, QueryEnvironment *queryEnv,
                                   DestReceiver *dest, QueryCompletion *qc) 
{
    Node       *parsetree = pstmt->utilityStmt;
    Oid         relid = InvalidOid;
    List       *added_fk_cols = NIL;    /* ADD COLUMN ... REFERENCES, checked after execution */

    if (IsA(parsetree, AlterTableStmt) || IsA(parsetree, CreateStmt))
    {
        ListCell   *cell;

        if (IsA(parsetree, AlterTableStmt))
        {
            AlterTableStmt *atstmt = (AlterTableStmt *)parsetree;
            bool        adds_fk = false;

            foreach(cell, atstmt->cmds)
            {
                AlterTableCmd *cmd = (AlterTableCmd *) lfirst(cell);

                if ((cmd->subtype == AT_AddConstraint && is_fk_constraint(cmd->def)) ||
                    (cmd->subtype == AT_AddColumn && column_def_has_fk(cmd->def)))
                {
                    adds_fk = true;
                    break;
                }
            }

            /* Resolve and lock the child once, the same way core does */
            if (adds_fk)
                relid = AlterTableLookupRelation(atstmt, AlterTableGetLockLevel(atstmt->cmds));

            /* Temporary and unlogged tables are exempt */
            if (OidIsValid(relid) && get_rel_persistence(relid) != RELPERSISTENCE_PERMANENT)
                relid = InvalidOid;

            /* InvalidOid here means IF EXISTS on a missing table: nothing to check */
            if (OidIsValid(relid))
            {
                foreach(cell, atstmt->cmds)
                {
                    AlterTableCmd *cmd = (AlterTableCmd *) lfirst(cell);

                    if (cmd->subtype == AT_AddConstraint && is_fk_constraint(cmd->def))
                    {
                        Constraint *constraint = (Constraint *) cmd->def;

                        if (!fk_columns_have_index(relid, constraint->fk_attrs))
                        {
                            elog(ERROR, "Foreign Key creation on an unindexed column is not allowed.");
                        }
                    }
                    else if (cmd->subtype == AT_AddColumn && column_def_has_fk(cmd->def))
                    {
                        char *colname = ((ColumnDef *) cmd->def)->colname;

                        /* ADD COLUMN IF NOT EXISTS on an existing column is a no-op */
                        if (cmd->missing_ok && get_attnum(relid, colname) != InvalidAttrNumber)
                            continue;

                        added_fk_cols = lappend(added_fk_cols, makeString(pstrdup(colname)));
                    }
                }
            }
        }
        else if (IsA(parsetree, CreateStmt))
        {
            CreateStmt *cstmt = (CreateStmt *) parsetree;
            foreach(cell, cstmt->tableElts)
            {
                if (IsA(lfirst(cell), Constraint))
                {
                    Constraint *constraint = (Constraint *) lfirst(cell);

                    /*
                     * Temporary and unlogged tables are exempt.  A table is also
                     * temporary when its creation schema resolves to pg_temp.
                     */
                    if (constraint->contype == CONSTR_FOREIGN &&
                        cstmt->relation->relpersistence == RELPERSISTENCE_PERMANENT &&
                        !isTempNamespace(RangeVarGetCreationNamespace(cstmt->relation)))
                    {
                        elog(ERROR, "Foreign Key creation is not allowed, first create table without FK then create indexes on FK column and use alter statement to add FK.");
                    }
                }
            }
        }
    }

    if (prev_ProcessUtility)
    {
        prev_ProcessUtility(pstmt, queryString, readOnlyTree, context, params, queryEnv, dest, qc);
    }
    else
    {
        standard_ProcessUtility(pstmt, queryString, readOnlyTree, context, params, queryEnv, dest, qc);
    }

    /* The new column (and any UNIQUE index added with it) exists only now */
    if (added_fk_cols != NIL)
    {
        ListCell   *cell;

        CommandCounterIncrement();

        foreach(cell, added_fk_cols)
        {
            if (!fk_columns_have_index(relid, list_make1(lfirst(cell))))
            {
                elog(ERROR, "Foreign Key creation on an unindexed column is not allowed.");
            }
        }
    }
}

/*
 * Does a valid, non-partial, non-expression index lead with exactly the
 * given referencing columns (in any order)?  The caller holds a lock on relid.
 */
static bool fk_columns_have_index(Oid relid, List *colnames)
{
    AttrNumber  fkattrs[INDEX_MAX_KEYS];
    int         nfk = 0;
    bool        result = false;
    Relation    child;
    List       *indexoids;
    ListCell   *lc;

    if (colnames == NIL)
        return false;

    foreach(lc, colnames)
    {
        char       *colname = strVal(lfirst(lc));
        AttrNumber  attnum = get_attnum(relid, colname);

        if (attnum <= 0)
            ereport(ERROR,
                    (errcode(ERRCODE_UNDEFINED_COLUMN),
                     errmsg("column \"%s\" referenced in foreign key constraint does not exist",
                            colname)));
        if (nfk >= INDEX_MAX_KEYS)
            ereport(ERROR,
                    (errcode(ERRCODE_TOO_MANY_COLUMNS),
                     errmsg("cannot have more than %d keys in a foreign key",
                            INDEX_MAX_KEYS)));
        fkattrs[nfk++] = attnum;
    }

    child = table_open(relid, NoLock);
    indexoids = RelationGetIndexList(child);

    foreach(lc, indexoids)
    {
        Relation    idx = index_open(lfirst_oid(lc), AccessShareLock);
        Form_pg_index ix = idx->rd_index;

        if (ix->indisvalid && ix->indisready && ix->indislive &&
            ix->indnkeyatts >= nfk &&
            RelationGetIndexPredicate(idx) == NIL &&
            RelationGetIndexExpressions(idx) == NIL)
        {
            bool        used[INDEX_MAX_KEYS] = {false};
            int         matched = 0;
            int         i;

            /* The first nfk index keys must be the FK columns, each used once */
            for (i = 0; i < nfk; i++)
            {
                int         j;

                for (j = 0; j < nfk; j++)
                {
                    if (!used[j] && ix->indkey.values[i] == fkattrs[j])
                    {
                        used[j] = true;
                        matched++;
                        break;
                    }
                }
            }
            result = (matched == nfk);
        }

        index_close(idx, AccessShareLock);

        if (result)
            break;
    }

    list_free(indexoids);
    table_close(child, NoLock);

    return result;
}

void _PG_init(void)
{
    prev_ProcessUtility = ProcessUtility_hook;
    ProcessUtility_hook = fkhunter_ProcessUtility;
}

void _PG_fini(void)
{
    ProcessUtility_hook = prev_ProcessUtility;
}
