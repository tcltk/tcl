/*
 * tclTypeCmd.c --
 *
 *	La commande « type » : def, alias, convert, get, match, is, forget,
 *	repeat, deref, les options des mots annotés. TIP « Types ».
 *
 * See the file "license.terms" for information on usage and redistribution of
 * this file, and for a DISCLAIMER OF ALL WARRANTIES.
 */

#include "tclTypesInt.h"
#include "tclCompile.h"
#include "tclTomMath.h"
#include <ctype.h>
#include <stddef.h>
#include <math.h>
#include "tclTypesLocal.h"

/* --------------------------------------------------------------------
 * type deref : le type d'une valeur dont les liens ont été suivis
 * -------------------------------------------------------------------- */

static int
HasLinkG(const TclType *tp, const TclType **stack, int depth)
{
    Tcl_Size i;

    if (tp == NULL) {
	return 0;
    }
    if (tp->kind == TCLT_VAR) {
	return 1;
    }
    for (i = 0; i < depth; i++) {
	if (stack[i] == tp) {
	    return 0;			/* type récursif : déjà en cours */
	}
    }
    if (depth >= 63) {
	return 0;
    }
    stack[depth] = tp;
    switch (tp->kind) {
    case TCLT_LIST:
    case TCLT_DICT:
	return HasLinkG(tp->elem, stack, depth + 1);
    case TCLT_PRODUCT:
    case TCLT_SUM:
	for (i = 0; i < tp->nfields; i++) {
	    if (HasLinkG(tp->fields[i].type, stack, depth + 1)) {
		return 1;
	    }
	}
	return 0;
    default:
	return 0;
    }
}

int
TclTypeHasLink(const TclType *tp)
{
    const TclType *stack[64];

    return HasLinkG(tp, stack, 0);
}

static TclType *
DerefTypeG(Tcl_Interp *interp, TypeData *d, TclType *tp, const TclType **stack,
	int depth)
{
    Tcl_Size i;
    TclType *e;

    if (!TclTypeHasLink(tp)) {
	return tp;
    }
    if (tp->kind == TCLT_VAR) {
	return tp->elem;		/* var.T donne T (var seul : string) */
    }
    /* Produits et sommes récursifs : le descripteur en cours est retrouvé
     * dans d->derefs. Une collection récursive sans produit ni somme n'a
     * pas de sens ici. */
    if (tp->kind == TCLT_LIST || tp->kind == TCLT_DICT) {
	for (i = 0; i < depth; i++) {
	    if (stack[i] == tp) {
		ERR(interp, "DEREF", "type deref: the recursive type %s "
			"contains links", tp->name);
		return NULL;
	    }
	}
    }
    stack[depth] = tp;
    switch (tp->kind) {
    case TCLT_LIST:
	e = DerefTypeG(interp, d, tp->elem, stack, depth + 1);
	if (e == NULL) {
	    return NULL;
	}
	return (tp->arity >= 0) ? TclTypesMakeListN(d, e, tp->arity)
		: tp->lenRange ? TclTypesMakeListRange(d, e, tp->lenMin,
		    tp->lenMax) : TclTypesMakeList(d, e);
    case TCLT_DICT: {
	TclDictKey *keys = NULL;

	e = DerefTypeG(interp, d, tp->elem, stack, depth + 1);
	if (e == NULL) {
	    return NULL;
	}
	if (tp->keyed) {
	    keys = (TclDictKey *) Tcl_Alloc(tp->nkeys * sizeof(TclDictKey));
	    for (i = 0; i < tp->nkeys; i++) {
		keys[i] = tp->keys[i];
		Tcl_IncrRefCount(keys[i].name);
		if (keys[i].defval != NULL) {
		    Tcl_IncrRefCount(keys[i].defval);
		}
		if (keys[i].defcmd != NULL) {
		    Tcl_IncrRefCount(keys[i].defcmd);
		}
	    }
	}
	return TclTypesMakeDict(d, e, tp->keyed, keys, tp->nkeys);
    }
    case TCLT_PRODUCT:
    case TCLT_SUM: {
	/*
	 * Le type est enregistré AVANT son contenu : un type récursif
	 * (tree(var) contient list.tree(var)) retombe alors sur ce même
	 * descripteur au lieu de boucler.
	 */

	Tcl_HashEntry *hPtr;
	TclType *nt;
	TclTypeField *f;
	char name[300];
	int isNew;

	hPtr = Tcl_CreateHashEntry(&d->derefs, (const char *) tp, &isNew);
	if (!isNew) {
	    return (TclType *) Tcl_GetHashValue(hPtr);
	}
	snprintf(name, sizeof(name), "deref(%.280s)", tp->name);
	nt = TclTypeNewType(d, tp->kind, name);
	Tcl_SetHashValue(hPtr, nt);
	f = (TclTypeField *) Tcl_Alloc(tp->nfields * sizeof(TclTypeField));
	memset(f, 0, tp->nfields * sizeof(TclTypeField));
	for (i = 0; i < tp->nfields; i++) {
	    f[i] = tp->fields[i];
	    if (f[i].type != NULL) {
		f[i].type = DerefTypeG(interp, d, f[i].type, stack, depth + 1);
		if (f[i].type == NULL) {
		    Tcl_DeleteHashEntry(hPtr);
		    Tcl_Free(f);
		    return NULL;
		}
	    }
	}
	for (i = 0; i < tp->nfields; i++) {
	    if (f[i].name != NULL) {
		Tcl_IncrRefCount(f[i].name);
	    }
	    if (f[i].literal != NULL) {
		Tcl_IncrRefCount(f[i].literal);
	    }
	    if (f[i].defval != NULL) {
		Tcl_IncrRefCount(f[i].defval);
	    }
	    if (f[i].defcmd != NULL) {
		Tcl_IncrRefCount(f[i].defcmd);
	    }
	}
	if (tp->kind == TCLT_SUM) {
	    TclTypeSortVariants(f, tp->nfields);
	}
	nt->fields = f;
	nt->nfields = tp->nfields;
	return nt;
    }
    default:
	return tp;
    }
}

TclType *
TclTypeDerefType(Tcl_Interp *interp, TclType *tp)
{
    const TclType *stack[64];

    return DerefTypeG(interp, TclTypeGetData(interp), tp, stack, 0);
}

static int
TypeDerefCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Tcl_Obj *res = NULL;

    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "value");
	return TCL_ERROR;
    }
    if (TclValueDeref(interp, objv[2], &res) != TCL_OK) {
	return TCL_ERROR;
    }
    Tcl_SetObjResult(interp, res);
    Tcl_DecrRefCount(res);
    return TCL_OK;
}

/*
 * 17 décembre (TIP 6, vectorisation) : type unfold VALEUR CHEMIN ?PROJECTION?
 *
 * Suit CHEMIN de valeur en valeur, en C, jusqu'à une valeur qui n'a pas ce
 * chemin parce qu'elle est dans une autre variante (la fin : "fin", "Fin") ;
 * rend la liste Tcl des valeurs rencontrées, ou de VALEUR(PROJECTION) pour
 * chacune. Les liens sont suivis (une liste à pointeurs se déplie comme une
 * liste en valeur) ; VALEUR peut être un lien (la tête). Un cycle de liens
 * est une erreur (Brent, sur les contenus).
 */
static int
UnfoldAtEnd(Tcl_Obj *v)
{
    TclType *tp = NULL;
    int variant = -1;

    return TclAnnotInfo(v, NULL, &tp, &variant, NULL) == 1 && tp != NULL
	    && tp->kind == TCLT_SUM && variant >= 0
	    && variant < (int) tp->nfields
	    && tp->fields[variant].type == NULL;	/* variante littérale */
}

/* La variante d'une case d'une valeur certifiée, sans revalider : un seul
 * littéral égal, ou un seul produit du bon nombre de champs ; sinon -1. */
static int
UnfoldVariant(const TclType *tp, Tcl_Obj *content)
{
    Tcl_Size j, n = -1, nl;
    int found = -1, listOk = -1, match;

    for (j = 0; j < tp->nfields; j++) {
	const TclType *ft = tp->fields[j].type;

	if (ft == NULL) {
	    Tcl_Obj *lit = tp->fields[j].literal;

	    if (lit == NULL) {
		return -1;
	    }
	    if (content->bytes == NULL && TclHasInternalRep(content,
		    &tclListType) && Tcl_ListObjLength(NULL, lit, &nl) == TCL_OK
		    && Tcl_ListObjLength(NULL, content, &n) == TCL_OK
		    && n != nl) {
		match = 0;
	    } else {
		match = strcmp(Tcl_GetString(lit), Tcl_GetString(content)) == 0;
	    }
	} else if (ft->kind == TCLT_PRODUCT) {
	    if (listOk < 0) {
		listOk = Tcl_ListObjLength(NULL, content, &n) == TCL_OK;
	    }
	    match = listOk && n == ft->nfields;
	} else {
	    return -1;
	}
	if (match) {
	    if (found >= 0) {
		return -1;
	    }
	    found = (int) j;
	}
    }
    return found;
}

/*
 * Un pas rapide : v est une somme dont la variante courante est un produit
 * (ou un produit) ; « seg0.seg1 » (variante.champ) ou « seg0 » (champ).
 * Rend la case (objet de la valeur, non retenu) et son type, ou 0 si la
 * forme n'est pas reconnue (on passe alors par PathRead).
 */
static int
UnfoldField(Tcl_Obj *v, const char *seg0, const char *seg1, Tcl_Obj **elemPtr,
	TclType **ftPtr)
{
    Tcl_Obj *content = NULL;
    TclType *tp = NULL;
    int variant = -1;
    const char *field = seg0;
    Tcl_Size fi;

    if (TclAnnotInfo(v, &content, &tp, &variant, NULL) != 1 || tp == NULL) {
	return 0;
    }
    if (tp->kind == TCLT_SUM) {
	if (variant < 0 || variant >= (int) tp->nfields
		|| tp->fields[variant].type == NULL) {
	    return 0;
	}
	if (seg1 != NULL) {
	    if (tp->fields[variant].name == NULL || strcmp(seg0,
		    Tcl_GetString(tp->fields[variant].name)) != 0) {
		return 0;
	    }
	    field = seg1;
	}
	tp = tp->fields[variant].type;
    } else if (seg1 != NULL) {
	return 0;
    }
    if (tp->kind != TCLT_PRODUCT
	    || (fi = TclTypeFieldIndex(tp, field)) < 0
	    || Tcl_ListObjIndex(NULL, content, fi, elemPtr) != TCL_OK
	    || *elemPtr == NULL) {
	return 0;
    }
    *ftPtr = tp->fields[fi].type;
    return 1;
}

/* « a.b » -> a, b ; « a » -> a, NULL ; plus de deux pas : 0. */
static int
UnfoldSplit(const char *path, char *buf, size_t bufLen, const char **s0,
	const char **s1)
{
    char *dot;

    if (strlen(path) >= bufLen || strpbrk(path, "()[]<>,:*") != NULL) {
	return 0;
    }
    strcpy(buf, path);
    dot = strchr(buf, '.');
    *s0 = buf;
    *s1 = NULL;
    if (dot != NULL) {
	*dot = '\0';
	*s1 = dot + 1;
	if (strchr(*s1, '.') != NULL || **s1 == '\0' || *s0[0] == '\0') {
	    return 0;
	}
    }
    return 1;
}

static int
TypeUnfoldCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    const char *path, *proj = NULL, *p0 = NULL, *p1 = NULL, *q0 = NULL,
	    *q1 = NULL;
    char pbuf[256], qbuf[256];
    int fastPath, fastProj = 0;
    Tcl_Obj *v, *next, *out, *item, *saved = NULL, *content, *elem;
    TclType *tp = NULL, *ft;
    Tcl_Size power = 1, lam = 0, slowSteps = 0;

    if (objc != 4 && objc != 5) {
	Tcl_WrongNumArgs(interp, 2, objv, "value path ?projection?");
	return TCL_ERROR;
    }
    path = Tcl_GetString(objv[3]);
    fastPath = UnfoldSplit(path, pbuf, sizeof(pbuf), &p0, &p1);
    if (objc == 5) {
	proj = Tcl_GetString(objv[4]);
	fastProj = UnfoldSplit(proj, qbuf, sizeof(qbuf), &q0, &q1);
    }
    v = objv[2];
    Tcl_IncrRefCount(v);
    if (TclAnnotInfo(v, &content, &tp, NULL, NULL) == 1 && tp != NULL
	    && tp->kind == TCLT_VAR) {
	/* la tête est un lien : on part de sa cible */
	if (TclVarRefGetObj(interp, content, &next) != TCL_OK) {
	    Tcl_DecrRefCount(v);
	    return TCL_ERROR;
	}
	Tcl_IncrRefCount(next);
	Tcl_DecrRefCount(v);
	v = next;
    }
    out = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(out);
    while (!UnfoldAtEnd(v)) {
	int viaLink = 0;

	/* la projection */
	if (proj != NULL) {
	    if (fastProj && UnfoldField(v, q0, q1, &elem, &ft)
		    && ft != NULL && ft->kind != TCLT_VAR) {
		Tcl_ListObjAppendElement(NULL, out, TCL_ANNOT_CONTENT(elem));
	    } else {
		if (TclTypePathRead(interp, v, proj, &item) != TCL_OK) {
		    goto error;
		}
		Tcl_ListObjAppendElement(NULL, out, TCL_ANNOT_CONTENT(item));
		Tcl_DecrRefCount(item);
	    }
	} else {
	    Tcl_ListObjAppendElement(NULL, out, v);
	}

	/* le pas */
	if (fastPath && UnfoldField(v, p0, p1, &elem, &ft) && ft != NULL) {
	    if (ft->kind == TCLT_VAR) {
		if (TclVarRefGetObj(interp, TCL_ANNOT_CONTENT(elem), &next)
			!= TCL_OK) {
		    goto error;
		}
		viaLink = 1;
	    } else if (TclIsAnnotated(elem)) {
		next = elem;
	    } else {
		int vi = ft->kind == TCLT_SUM ? UnfoldVariant(ft, elem) : -1;

		if (ft->kind == TCLT_SUM && vi < 0 && TclTypeValidate(interp,
			ft, elem, -1, &vi) != TCL_OK) {
		    goto error;
		}
		next = TclNewAnnotated(interp, ft, vi, elem);
	    }
	    Tcl_IncrRefCount(next);
	} else {
	    if (TclTypePathRead(interp, v, path, &next) != TCL_OK) {
		goto error;
	    }
	    /* le chemin lent rend des copies : un cycle ne s'y voit pas aux
	     * objets ; une borne le coupe */
	    if (++slowSteps > (1 << 24)) {
		Tcl_DecrRefCount(next);
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("type unfold: more than "
			"%d steps along \"%s\" (a cycle of links?)", 1 << 24,
			path));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNFOLD", "CYCLE",
			(char *) NULL);
		goto error;
	    }
	}
	Tcl_DecrRefCount(v);
	v = next;

	/* Brent, sur les valeurs atteintes par un lien (un cycle ne passe
	 * que par des liens) ; l'objet gardé est retenu */
	if (viaLink) {
	    Tcl_Obj *vc = TCL_ANNOT_CONTENT(v);

	    if (vc == saved) {
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("type unfold: the path "
			"\"%s\" loops (a cycle of links)", path));
		Tcl_SetErrorCode(interp, "TCL", "TYPE", "UNFOLD", "CYCLE",
			(char *) NULL);
		goto error;
	    }
	    if (++lam == power) {
		Tcl_IncrRefCount(vc);
		if (saved != NULL) {
		    Tcl_DecrRefCount(saved);
		}
		saved = vc;
		power *= 2;
		lam = 0;
	    }
	}
    }
    Tcl_DecrRefCount(v);
    if (saved != NULL) {
	Tcl_DecrRefCount(saved);
    }
    Tcl_SetObjResult(interp, out);
    Tcl_DecrRefCount(out);
    return TCL_OK;

  error:
    Tcl_DecrRefCount(v);
    if (saved != NULL) {
	Tcl_DecrRefCount(saved);
    }
    Tcl_DecrRefCount(out);
    return TCL_ERROR;
}

/*
 * 17 décembre (TIP 6, par lots) : l'inverse de type unfold.
 *
 *   type fold S/v NEXT ITEMS TAIL ?-into NS?
 *
 * Bâtit, depuis la fin de ITEMS, une chaîne de cellules de la variante v
 * (un produit) de la somme S : le champ NEXT de chaque cellule reçoit la
 * suite (TAIL pour la dernière) ; les autres champs, l'élément (un seul
 * autre champ) ou ses éléments (plusieurs). Rend la tête.
 *
 *   sans -into : une valeur (NEXT est de type S) ; TAIL une valeur de S ;
 *   -into NS   : chaque cellule dans une variable typée neuve NS::c<k> (k
 *		  pris dans NS::id, incrémenté) ; NEXT est un lien var.S ;
 *		  TAIL un lien ({&}…) ; le résultat, le lien vers la tête.
 */
static int
TypeFoldCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    TclType *want, *root, *ptp, *nt, *lt = NULL;
    Tcl_Size ni, nitems, i, j, m, id = 0;
    int vi, into = 0, rc = TCL_ERROR;
    Tcl_Obj **items, *acc, *tail, *ns = NULL, *idName = NULL, *lc = NULL;
    const char *tt;
    Tcl_Size tl;

    if (objc != 6 && objc != 8) {
	goto usage;
    }
    if (objc == 8) {
	if (strcmp(Tcl_GetString(objv[6]), "-into") != 0) {
	    goto usage;
	}
	into = 1;
    }
    tt = Tcl_GetStringFromObj(objv[2], &tl);
    want = TclTypeParse(interp, tt, tl);
    if (want == NULL) {
	return TCL_ERROR;
    }
    if (want->variantOf != NULL) {
	root = want->variantOf;
	vi = (int) want->variantIdx;
	ptp = root->fields[vi].type;
    } else {
	root = NULL;
	vi = -1;
	ptp = want;
    }
    if (ptp == NULL || ptp->kind != TCLT_PRODUCT) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("type fold: \"%s\" is not a "
		"variant with fields (S/v, v a product)", tt));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "FOLD", (char *) NULL);
	return TCL_ERROR;
    }
    if (root == NULL) {
	root = want;			/* un produit récursif sans somme */
    }
    ni = TclTypeFieldIndex(ptp, Tcl_GetString(objv[3]));
    if (ni < 0) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("type fold: %s has no field "
		"\"%s\"", ptp->name, Tcl_GetString(objv[3])));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "FOLD", (char *) NULL);
	return TCL_ERROR;
    }
    nt = ptp->fields[ni].type;
    if (into ? (nt->kind != TCLT_VAR || nt->elem != root)
	    : (nt != root)) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("type fold: the field \"%s\" "
		"must be %s%s", Tcl_GetString(objv[3]), into ? "a link to "
		: "of type ", root->name));
	Tcl_SetErrorCode(interp, "TCL", "TYPE", "FOLD", (char *) NULL);
	return TCL_ERROR;
    }
    if (Tcl_ListObjGetElements(interp, objv[4], &nitems, &items) != TCL_OK) {
	return TCL_ERROR;
    }
    m = ptp->nfields - 1;
    tail = objv[5];

    /* la queue */
    if (into) {
	if (TclAnnotInfo(tail, &lc, &lt, NULL, NULL) != 1 || lt == NULL
		|| lt->kind != TCLT_VAR || (lt->elem != root && lt->elem != NULL
		&& lt->elem->kind != TCLT_STRING)) {
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type fold: with -into, "
		    "the tail is a link (write {&}%s)", Tcl_GetString(tail)));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "FOLD", (char *) NULL);
	    return TCL_ERROR;
	}
	acc = lc;			/* le nom canonique */
	ns = objv[7];
	idName = Tcl_ObjPrintf("%s::id", Tcl_GetString(ns));
	Tcl_IncrRefCount(idName);
	{
	    Tcl_Obj *idv = Tcl_ObjGetVar2(interp, idName, NULL, 0);

	    if (idv != NULL && Tcl_GetSizeIntFromObj(NULL, idv, &id) != TCL_OK) {
		id = 0;
	    }
	}
    } else {
	TclType *tv = NULL;

	if (TclAnnotCertified(tail, &tv, &vi) && tv == root) {
	    acc = tail;
	} else {
	    int dv = -1;

	    if (TclTypeValidate(interp, root, TCL_ANNOT_CONTENT(tail), -1, &dv)
		    != TCL_OK) {
		return TCL_ERROR;
	    }
	    acc = TclNewAnnotated(interp, root, dv, TCL_ANNOT_CONTENT(tail));
	}
	vi = want->variantOf != NULL ? (int) want->variantIdx : -1;
    }
    Tcl_IncrRefCount(acc);

    for (i = nitems - 1; i >= 0; i--) {
	Tcl_Obj *cell = Tcl_NewListObj(ptp->nfields, NULL), **iv = &items[i],
		*val, *next;
	Tcl_Size ic = 1, k = 0;

	if (m > 1 && Tcl_ListObjGetElements(interp, items[i], &ic, &iv)
		!= TCL_OK) {
	    Tcl_DecrRefCount(cell);
	    goto done;
	}
	if (m != 1 && ic != m) {
	    Tcl_DecrRefCount(cell);
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf("type fold: item %"
		    TCL_SIZE_MODIFIER "d has %" TCL_SIZE_MODIFIER "d values, "
		    "%s needs %" TCL_SIZE_MODIFIER "d", i, ic, ptp->name, m));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "FOLD", (char *) NULL);
	    goto done;
	}
	for (j = 0; j < ptp->nfields; j++) {
	    if (j == ni) {
		Tcl_ListObjAppendElement(NULL, cell, acc);
		continue;
	    }
	    if (TclTypeValidate(interp, ptp->fields[j].type,
		    TCL_ANNOT_CONTENT(iv[k]), -1, NULL) != TCL_OK) {
		Tcl_DecrRefCount(cell);
		Tcl_SetObjResult(interp, Tcl_ObjPrintf("type fold: item %"
			TCL_SIZE_MODIFIER "d, field \"%s\": %s", i,
			Tcl_GetString(ptp->fields[j].name),
			Tcl_GetString(Tcl_GetObjResult(interp))));
		goto done;
	    }
	    Tcl_ListObjAppendElement(NULL, cell, iv[k]);
	    k++;
	}
	val = TclNewAnnotated(interp, root, vi, cell);
	if (into) {
	    Tcl_Obj *name, *link, *lcn;
	    TclType *ltp;

	    name = Tcl_ObjPrintf("%s::c%" TCL_SIZE_MODIFIER "d",
		    Tcl_GetString(ns), ++id);
	    Tcl_IncrRefCount(name);
	    /* déclarer, comme set {S}nom valeur : le contrat de la variable */
	    Tcl_IncrRefCount(val);
	    next = TclTypedVarDeclare(interp, name, val);
	    Tcl_DecrRefCount(val);
	    if (next == NULL || TclLinkWord(interp, name, &link) != TCL_OK) {
		Tcl_DecrRefCount(name);
		goto done;
	    }
	    Tcl_DecrRefCount(name);
	    Tcl_IncrRefCount(link);
	    TclAnnotInfo(link, &lcn, &ltp, NULL, NULL);
	    next = TCL_ANNOT_CONTENT(link);
	    Tcl_IncrRefCount(next);
	    Tcl_DecrRefCount(link);
	} else {
	    next = val;
	    Tcl_IncrRefCount(next);
	}
	Tcl_DecrRefCount(acc);
	acc = next;
    }
    if (into) {
	Tcl_Obj *res;

	if (Tcl_ObjSetVar2(interp, idName, NULL, Tcl_NewWideIntObj(id),
		TCL_LEAVE_ERR_MSG) == NULL) {
	    goto done;
	}
	res = TclNewAnnotated(interp, lt, -1, acc);
	Tcl_SetObjResult(interp, res);
    } else {
	Tcl_SetObjResult(interp, acc);
    }
    rc = TCL_OK;

  done:
    Tcl_DecrRefCount(acc);
    if (idName != NULL) {
	Tcl_DecrRefCount(idName);
    }
    return rc;

  usage:
    Tcl_WrongNumArgs(interp, 2, objv, "S/variant next items tail ?-into ns?");
    return TCL_ERROR;
}

/*
 * 17 décembre (arènes) : type sweep ARÈNE RACINES
 *
 * Marque les variables de l'espace ARÈNE atteintes depuis RACINES en
 * suivant tous les liens var (à toute profondeur dans les valeurs :
 * produits, sommes, listes, dicts), puis supprime les variables TYPÉES de
 * l'arène qui ne sont pas atteintes. Les variables non typées (un compteur)
 * restent. Une racine est un lien ({&}…) ou un nom (relatif à l'arène).
 * Les liens qui sortent de l'arène ne sont pas suivis. Rend le nombre de
 * variables supprimées. Un cycle ne pose pas de problème : un nom n'est
 * visité qu'une fois.
 */
typedef struct {
    Tcl_HashTable seen;		/* noms canoniques marqués */
    Tcl_Obj *work;		/* noms à visiter */
    const char *prefix;		/* "::arène::" */
    Tcl_Size plen;
} SweepState;

static void
SweepPush(SweepState *st, Tcl_Obj *name)
{
    const char *n = Tcl_GetString(name);
    int isNew;

    if (strncmp(n, st->prefix, st->plen) != 0
	    || strchr(n + st->plen, ':') != NULL) {
	return;				/* hors de l'arène */
    }
    Tcl_CreateHashEntry(&st->seen, n, &isNew);
    if (isNew) {
	Tcl_ListObjAppendElement(NULL, st->work, name);
    }
}

static void
SweepVisit(Tcl_Interp *interp, SweepState *st, TclType *tp, int variant,
	Tcl_Obj *content, int depth)
{
    Tcl_Size i, n;
    Tcl_Obj **ev;

    if (tp == NULL || content == NULL || depth > 200) {
	return;
    }
    switch (tp->kind) {
    case TCLT_VAR:
	SweepPush(st, TCL_ANNOT_CONTENT(content));
	return;
    case TCLT_PRODUCT:
	if (Tcl_ListObjGetElements(NULL, content, &n, &ev) != TCL_OK) {
	    return;
	}
	for (i = 0; i < n && i < tp->nfields; i++) {
	    TclType *ft = tp->fields[i].type, *et = NULL;
	    Tcl_Obj *ec = ev[i];
	    int ev2 = -1;

	    if (TclAnnotInfo(ev[i], &ec, &et, &ev2, NULL) != 1) {
		ec = ev[i];
		ev2 = -1;
	    }
	    SweepVisit(interp, st, ft, ev2, ec, depth + 1);
	}
	return;
    case TCLT_SUM:
	if (variant < 0 && TclTypeValidate(NULL, tp, content, -1, &variant)
		!= TCL_OK) {
	    return;
	}
	if (variant >= 0 && variant < (int) tp->nfields
		&& tp->fields[variant].type != NULL) {
	    SweepVisit(interp, st, tp->fields[variant].type, -1, content,
		    depth + 1);
	}
	return;
    case TCLT_LIST:
	if (Tcl_ListObjGetElements(NULL, content, &n, &ev) != TCL_OK) {
	    return;
	}
	for (i = 0; i < n; i++) {
	    Tcl_Obj *ec = ev[i];
	    TclType *et = NULL;
	    int ev2 = -1;

	    if (TclAnnotInfo(ev[i], &ec, &et, &ev2, NULL) != 1) {
		ec = ev[i];
		ev2 = -1;
	    }
	    SweepVisit(interp, st, tp->elem, ev2, ec, depth + 1);
	}
	return;
    case TCLT_DICT: {
	Tcl_DictSearch search;
	Tcl_Obj *k, *v;
	int done;

	if (Tcl_DictObjFirst(NULL, content, &search, &k, &v, &done)
		!= TCL_OK) {
	    return;
	}
	for (; !done; Tcl_DictObjNext(&search, &k, &v, &done)) {
	    SweepVisit(interp, st, tp->elem, -1, TCL_ANNOT_CONTENT(v),
		    depth + 1);
	}
	Tcl_DictObjDone(&search);
	return;
    }
    default:
	return;
    }
}

static int
TypeSweepCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    SweepState st;
    Tcl_Obj *arena, **rv, *cmd[2], *vars, **vv, *canon;
    Tcl_Size nr, nv, i, removed = 0;
    int rc = TCL_ERROR;
    const char *an;

    if (objc != 4) {
	Tcl_WrongNumArgs(interp, 2, objv, "arena roots");
	return TCL_ERROR;
    }
    an = Tcl_GetString(objv[2]);
    if (Tcl_FindNamespace(interp, an, NULL, TCL_LEAVE_ERR_MSG) == NULL) {
	return TCL_ERROR;
    }
    {
	Tcl_Namespace *ns = Tcl_FindNamespace(interp, an, NULL, 0);

	arena = Tcl_ObjPrintf("%s::", ns->fullName);
	if (strcmp(ns->fullName, "::") == 0) {
	    Tcl_SetObjResult(interp, Tcl_NewStringObj("type sweep: the arena "
		    "can not be the global namespace", -1));
	    Tcl_SetErrorCode(interp, "TCL", "TYPE", "SWEEP", (char *) NULL);
	    Tcl_DecrRefCount(arena);
	    return TCL_ERROR;
	}
    }
    Tcl_IncrRefCount(arena);
    if (Tcl_ListObjGetElements(interp, objv[3], &nr, &rv) != TCL_OK) {
	Tcl_DecrRefCount(arena);
	return TCL_ERROR;
    }
    Tcl_InitHashTable(&st.seen, TCL_STRING_KEYS);
    st.work = Tcl_NewListObj(0, NULL);
    Tcl_IncrRefCount(st.work);
    st.prefix = Tcl_GetStringFromObj(arena, &st.plen);

    /* les racines */
    for (i = 0; i < nr; i++) {
	Tcl_Obj *lc = NULL, *nm;
	TclType *lt = NULL;

	if (TclAnnotInfo(rv[i], &lc, &lt, NULL, NULL) == 1 && lt != NULL
		&& lt->kind == TCLT_VAR) {
	    nm = lc;
	} else if (strncmp(Tcl_GetString(rv[i]), "::", 2) == 0) {
	    nm = rv[i];
	} else {
	    nm = Tcl_ObjPrintf("%s%s", st.prefix, Tcl_GetString(rv[i]));
	}
	Tcl_IncrRefCount(nm);
	if (TclVarRefCanon(interp, nm, &canon) != TCL_OK) {
	    Tcl_DecrRefCount(nm);
	    goto done;
	}
	Tcl_DecrRefCount(nm);
	Tcl_IncrRefCount(canon);
	SweepPush(&st, canon);
	Tcl_DecrRefCount(canon);
    }

    /* marquer : chaque nom une fois */
    for (i = 0; ; i++) {
	Tcl_Obj *name, *val, *content = NULL;
	TclType *tp = NULL;
	int variant = -1;
	Tcl_Size nw;

	Tcl_ListObjLength(NULL, st.work, &nw);
	if (i >= nw) {
	    break;
	}
	Tcl_ListObjIndex(NULL, st.work, i, &name);
	if (TclVarRefGet(interp, Tcl_GetString(name), &val) != TCL_OK) {
	    Tcl_ResetResult(interp);	/* un lien vers une variable absente */
	    continue;
	}
	Tcl_IncrRefCount(val);
	if (TclAnnotInfo(val, &content, &tp, &variant, NULL) != 1) {
	    tp = TclVarRefType(interp, Tcl_GetString(name));
	    content = val;
	    variant = -1;
	}
	SweepVisit(interp, &st, tp, variant, content, 0);
	Tcl_DecrRefCount(val);
    }

    /* balayer : les variables typées de l'arène non atteintes */
    cmd[0] = Tcl_NewStringObj("info", -1);
    cmd[1] = Tcl_ObjPrintf("%s*", st.prefix);
    Tcl_IncrRefCount(cmd[0]);
    Tcl_IncrRefCount(cmd[1]);
    {
	Tcl_Obj *full[3];

	full[0] = cmd[0];
	full[1] = Tcl_NewStringObj("vars", -1);
	full[2] = cmd[1];
	Tcl_IncrRefCount(full[1]);
	rc = Tcl_EvalObjv(interp, 3, full, TCL_EVAL_GLOBAL);
	Tcl_DecrRefCount(full[1]);
    }
    Tcl_DecrRefCount(cmd[0]);
    Tcl_DecrRefCount(cmd[1]);
    if (rc != TCL_OK) {
	goto done;
    }
    vars = Tcl_GetObjResult(interp);
    Tcl_IncrRefCount(vars);
    Tcl_ListObjGetElements(NULL, vars, &nv, &vv);
    rc = TCL_OK;
    for (i = 0; i < nv; i++) {
	const char *vn = Tcl_GetString(vv[i]);

	if (Tcl_FindHashEntry(&st.seen, vn) != NULL
		|| TclVarRefType(interp, vn) == NULL) {
	    continue;
	}
	if (Tcl_UnsetVar2(interp, vn, NULL, TCL_LEAVE_ERR_MSG) != TCL_OK) {
	    rc = TCL_ERROR;
	    break;
	}
	removed++;
    }
    Tcl_DecrRefCount(vars);
    if (rc == TCL_OK) {
	Tcl_SetObjResult(interp, Tcl_NewWideIntObj(removed));
    }

  done:
    Tcl_DeleteHashTable(&st.seen);
    Tcl_DecrRefCount(st.work);
    Tcl_DecrRefCount(arena);
    return rc;
}

/* --------------------------------------------------------------------
 * La commande "type" : def, alias, convert
 * -------------------------------------------------------------------- */

void
TclTypeCopyInto(TclType *into, const TclType *res)
{
    Tcl_Size i;

    into->kind = res->kind;
    into->key = res->key;
    into->elem = res->elem;
    into->arity = res->arity;
    into->keyed = res->keyed;
    into->varTyped = res->varTyped;
    into->bitWidth = res->bitWidth;
    into->bitMsb0 = res->bitMsb0;
    into->binKind = res->binKind;
    into->binSize = res->binSize;
    into->binEnd = res->binEnd;
    into->binEnc = res->binEnc;
    into->binDyn = res->binDyn;
    into->binAt = res->binAt;
    into->binAtBody = res->binAtBody;
    into->binLink = res->binLink;
    into->binTag = res->binTag;
    into->sumMode = res->sumMode;
    into->variantOf = res->variantOf;	/* v18b : type def chaud temp/celsius */
    into->variantIdx = res->variantIdx;
    if (res->pred != NULL && into->pred == NULL) {
	/* v17u : type def pair int(($%2==0)) : le prédicat suit */
	into->pred = res->pred;
	Tcl_IncrRefCount(into->pred);
	into->predBase = res->predBase;
	into->predInterp = res->predInterp;
    }
    if (into->family == NULL && res->family != NULL) {
	/* type def mm {grandeur(L, 0.001)} : mm hérite de la famille et des
	 * paramètres de l'instance (règles de famille de type convert). */
	into->family = res->family;
	into->familyArgs = res->familyArgs;
	Tcl_IncrRefCount(into->familyArgs);
    }
    if (res->nkeys > 0) {
	into->keys = (TclDictKey *) Tcl_Alloc(res->nkeys * sizeof(TclDictKey));
	into->nkeys = res->nkeys;
	for (i = 0; i < res->nkeys; i++) {
	    into->keys[i] = res->keys[i];
	    Tcl_IncrRefCount(into->keys[i].name);
	    if (into->keys[i].defval != NULL) {
		Tcl_IncrRefCount(into->keys[i].defval);
	    }
	    if (into->keys[i].defcmd != NULL) {
		Tcl_IncrRefCount(into->keys[i].defcmd);
	    }
	}
    }
    if (res->kind == TCLT_INT || res->kind == TCLT_DOUBLE
	    || res->kind == TCLT_STRING) {
	into->under = (TclType *) res;
    }
    if (res->nfields > 0) {
	into->fields = (TclTypeField *) Tcl_Alloc(
		res->nfields * sizeof(TclTypeField));
	into->nfields = res->nfields;
	for (i = 0; i < res->nfields; i++) {
	    into->fields[i] = res->fields[i];
	    if (into->fields[i].name != NULL) {
		Tcl_IncrRefCount(into->fields[i].name);
	    }
	    if (into->fields[i].literal != NULL) {
		Tcl_IncrRefCount(into->fields[i].literal);
	    }
	    if (into->fields[i].defval != NULL) {
		Tcl_IncrRefCount(into->fields[i].defval);
	    }
	    if (into->fields[i].defcmd != NULL) {
		Tcl_IncrRefCount(into->fields[i].defcmd);
	    }
	}
    }
}

/* L'argument de définition : annotation du parseur ({double}x) ou mot
 * ordinaire. Dans le premier cas on reconstruit le texte {type}suffixe,
 * que l'analyseur de types lit comme un groupe nommé : {double}x est donc
 * un produit à un champ. Pour une liste de point, on écrit list.point. */
static const char *
DefinitionText(Tcl_Interp *interp, Tcl_Obj *obj, Tcl_DString *ds)
{
    Tcl_Obj *content, *raw;
    int kind = TclAnnotInfo(obj, &content, NULL, NULL, &raw);

    (void) interp;
    Tcl_DStringInit(ds);
    if (kind == 2) {
	Tcl_DStringAppend(ds, "{", 1);
	Tcl_DStringAppend(ds, Tcl_GetString(raw), TCL_AUTO_LENGTH);
	Tcl_DStringAppend(ds, "}", 1);
	Tcl_DStringAppend(ds, Tcl_GetString(content), TCL_AUTO_LENGTH);
    } else {
	Tcl_DStringAppend(ds, Tcl_GetString(obj), TCL_AUTO_LENGTH);
    }
    return Tcl_DStringValue(ds);
}

static int
CheckNewName(Tcl_Interp *interp, TypeData *d, const char *full)
{
    const char *q, *name = full;

    /* v16u : NAME est déjà qualifié (::geom::point) ; seul le dernier mot
     * est un nom de type (l'espace de noms est celui de Tcl). */
    for (q = full; q[0] != '\0'; q++) {
	if (q[0] == ':' && q[1] == ':') {
	    name = q + 2;
	}
    }
    if (name[0] == '\0') {
	ERR(interp, "NAME", "empty type name");
	return TCL_ERROR;
    }
    /* Un nom de type est un mot nu : lettres, chiffres, "_" (le même
     * jeu de caractères que l'analyseur), sans chiffre initial. Les noms
     * canoniques anonymes (list<int>, prod<...>) ne peuvent donc jamais
     * entrer en collision avec un nom défini par l'utilisateur. */
    if (isdigit((unsigned char) name[0])) {
	ERR(interp, "NAME", "bad type name \"%s\"", name);
	return TCL_ERROR;
    }
    for (q = name; *q != '\0'; q++) {
	if (!TclTypeIsNameChar(*q)) {
	    ERR(interp, "NAME", "bad type name \"%s\"", name);
	    return TCL_ERROR;
	}
    }
    if (strcmp(name, "type") == 0) {
	ERR(interp, "NAME", "type \"type\" is reserved: it names the kind of a "
		"parameter, as in {type}T");
	return TCL_ERROR;
    }
    if (Tcl_FindHashEntry(&d->generics, full) != NULL) {
	ERR(interp, "NAME", "type \"%s\" is already defined", full);
	return TCL_ERROR;
    }
    if (Tcl_FindHashEntry(&d->names, full) != NULL) {
	ERR(interp, "NAME", "type \"%s\" is %s", full,
		strcmp(name, "int") == 0 || strcmp(name, "double") == 0
		|| strcmp(name, "string") == 0 || strcmp(name, "list") == 0
		|| strcmp(name, "dict") == 0 || strcmp(name, "array") == 0
		|| strcmp(name, "var") == 0
		? "reserved" : "already defined");
	return TCL_ERROR;
    }
    return TCL_OK;
}

static int
TypeDefine(Tcl_Interp *interp, TypeData *d, Tcl_Obj *nameObj, Tcl_Obj *defObj,
	int alias)
{
    const char *name = Tcl_GetString(nameObj);
    Tcl_DString ds;
    TypeEnv env;
    TclType *into = NULL, *res = NULL;
    const TclType *stack[64];
    int isNew;
    const char *text;

    if (strchr(name, '(') != NULL) {
	/* type def matrix({int}i, {int}j) {...} : un type paramétré. */

	int rc;

	text = DefinitionText(interp, defObj, &ds);
	rc = TclTypesDefineGeneric(interp, d, name, (Tcl_Size) strlen(name),
		text, Tcl_DStringLength(&ds), alias);
	Tcl_DStringFree(&ds);
	return rc;
    }
    if (CheckNewName(interp, d, name) != TCL_OK) {
	return TCL_ERROR;
    }
    text = DefinitionText(interp, defObj, &ds);
    memset(&env, 0, sizeof(env));
    env.d = d;
    if (!alias) {
	into = TclTypeNewType(d, TCLT_STRING, name);
	into->nominal = 1;
	env.selfName = into->name;		/* auto-référence permise */
	env.self = into;
	env.into = into;
    }
    if (TclCompileType(interp, text, Tcl_DStringLength(&ds), &env)
	    != TCL_OK) {
	Tcl_DStringFree(&ds);
	return TCL_ERROR;
    }
    res = env.result;
    Tcl_DStringFree(&ds);
    if (!alias) {
	if (res == into && into->kind == TCLT_STRING && into->nfields == 0) {
	    ERR(interp, "SYNTAX", "type \"%s\" cannot be defined as itself",
		    name);
	    return TCL_ERROR;
	}
	if (res != into) {
	    TclTypeCopyInto(into, res);
	}
	if (!TclTypeInhabited(into, stack, 0)) {
	    ERR(interp, "RECURSIVE", "type \"%s\" has no finite value: every "
		    "recursive reference must go through a sum variant or a "
		    "collection", name);
	    return TCL_ERROR;
	}
	res = into;
    }
    Tcl_SetHashValue(Tcl_CreateHashEntry(&d->names, name, &isNew), res);
    d->gen++;
    return TCL_OK;
}

static int
TypeConvertCmd(Tcl_Interp *interp, TypeData *d, Tcl_Obj *fromObj,
	Tcl_Obj *toObj, Tcl_Obj *lambda)
{
    char key[2 * 128 + 2], side[2][128];
    int isNew, i;
    Tcl_HashEntry *hPtr;
    Tcl_Obj *objs[2];

    /*
     * Chaque côté est un type défini, ou une FAMILLE (type def paramétré,
     * « grandeur » pour grandeur(L, 0.001)) : la règle vaut alors pour
     * toutes ses instances, et sa lambda reçoit en plus les paramètres
     * de l'instance (un produit) : {x de vers}, {x de} ou {x vers}.
     */
    objs[0] = fromObj;
    objs[1] = toObj;
    {
	/*
	 * Deux variantes d'une même somme : type convert S/a S/b {{x} ...}.
	 * La règle sert à la lecture d'une variante inactive ($v(b)) et au
	 * cast explicite {S.b}$v ; elle n'intervient jamais dans la déduction.
	 */
	TclType *vs[2] = {NULL, NULL};
	Tcl_Size vi[2] = {-1, -1};
	int nv = 0;

	for (i = 0; i < 2; i++) {
	    const char *nm = Tcl_GetString(objs[i]);
	    const char *dot = strrchr(nm, '/');

	    if (dot != NULL && TclTypesFindName(interp, d, &d->names, nm, -1,
		    NULL, NULL) == NULL) {
		Tcl_HashEntry *h;

		h = TclTypesFindName(interp, d, &d->names, nm, dot - nm, NULL,
			NULL);
		if (h != NULL && Tcl_GetHashValue(h) != NULL
			&& ((TclType *) Tcl_GetHashValue(h))->kind == TCLT_SUM) {
		    vs[i] = (TclType *) Tcl_GetHashValue(h);
		    vi[i] = TclTypeFieldIndex(vs[i], dot + 1);
		    if (vi[i] < 0) {
			ERR(interp, "UNKNOWN", "type convert: %s has no variant "
				"\"%s\"", vs[i]->name, dot + 1);
			return TCL_ERROR;
		    }
		    nv++;
		}
	    }
	}
	if (nv > 0) {
	    if (nv != 2 || vs[0] != vs[1]) {
		ERR(interp, "SYNTAX", "type convert between variants needs two "
			"variants of the same sum, as in S/a S/b, not \"%s\" and "
			"\"%s\"", Tcl_GetString(fromObj), Tcl_GetString(toObj));
		return TCL_ERROR;
	    }
	    if (vi[0] == vi[1]) {
		ERR(interp, "SYNTAX", "type convert: \"%s\" and \"%s\" are the "
			"same variant", Tcl_GetString(fromObj),
			Tcl_GetString(toObj));
		return TCL_ERROR;
	    }
	    snprintf(key, sizeof(key), "%s/%s\1%s/%s", vs[0]->name,
		    Tcl_GetString(vs[0]->fields[vi[0]].name), vs[1]->name,
		    Tcl_GetString(vs[1]->fields[vi[1]].name));
	    goto store;
	}
    }
    for (i = 0; i < 2; i++) {
	const char *nm = Tcl_GetString(objs[i]);
	Tcl_HashEntry *h = TclTypesFindName(interp, d, &d->names, nm, -1,
		NULL, NULL);

	if (h != NULL && Tcl_GetHashValue(h) != NULL) {
	    snprintf(side[i], sizeof(side[i]), "%s",
		    ((TclType *) Tcl_GetHashValue(h))->name);
	} else if ((h = TclTypesFindName(interp, d, &d->generics, nm, -1,
		NULL, NULL)) != NULL) {
	    snprintf(side[i], sizeof(side[i]), "@%s",
		    (const char *) Tcl_GetHashKey(&d->generics, h));
	} else {
	    ERR(interp, "UNKNOWN", "type convert needs two defined types or "
		    "type families, not \"%s\"", nm);
	    return TCL_ERROR;
	}
    }
    snprintf(key, sizeof(key), "%s\1%s", side[0], side[1]);
  store:
    hPtr = Tcl_CreateHashEntry(&d->converts, key, &isNew);
    if (!isNew) {
	Tcl_DecrRefCount((Tcl_Obj *) Tcl_GetHashValue(hPtr));
    }
    lambda = Tcl_DuplicateObj(lambda);
    Tcl_IncrRefCount(lambda);
    Tcl_SetHashValue(hPtr, lambda);
    return TCL_OK;
}

/*
 * "type get valeur" : le type d'une valeur (donc d'une variable : type get
 * $L). Le résultat est le nom du type ({int}n -> int, {list<int>}L ->
 * list<int>, {Complex}z -> Complex). Pour une somme, la variante suit :
 * Val.i. Une valeur sans annotation n'a pas de
 * type : le résultat est la chaîne vide ; une annotation brute {texte}
 * rend son texte. Pour tester le type d'une variable par son nom, utiliser
 * l'opérateur "is" de expr.
 */

static int
TypeGetCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "value");
	return TCL_ERROR;
    }
    /* Le type résolu seul ; les notes se lisent avec « note get ». */
    Tcl_SetObjResult(interp, TclAnnotDisplay(interp, objv[2], 0));
    return TCL_OK;
}

static int LinkReprBody(Tcl_Interp *interp, TclType *tp, int depth,
	Tcl_Obj *vis, Tcl_Obj **objPtr);

/* Un lien qui se retrouve lui-même dans sa propre cible (liste chaînée,
 * arbre) : la seconde occurrence est la représentation {linkref NOM}, que
 * type binary développe à la demande. */

int
TclTypeLinkRepr(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr)
{
    TypeData *d = TclTypeGetData(interp);
    int i, rc;
    Tcl_Obj *r;

    for (i = 0; i < d->nLinkStack; i++) {
	if (d->linkStack[i] == tp) {
	    r = Tcl_NewListObj(0, NULL);
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("linkref", -1));
	    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(tp->name, -1));
	    *objPtr = r;
	    return TCL_OK;
	}
    }
    if (d->nLinkStack >= 32) {
	ERR(interp, "BIN", "type %s is too deeply nested for a binary layout",
		tp->name);
	return TCL_ERROR;
    }
    d->linkStack[d->nLinkStack++] = tp;
    rc = LinkReprBody(interp, tp, depth, vis, objPtr);
    d->nLinkStack--;
    return rc;
}

static int
LinkReprBody(
    Tcl_Interp *interp,
    TclType *tp,
    int depth,
    Tcl_Obj *vis,
    Tcl_Obj **objPtr)
{
    TclBinLink *lk = tp->binLink;
    TclType *target = lk->target;
    Tcl_Obj *reprR = NULL, *targR = NULL, *r;
    const char *optName = "";
    const char *nullText = lk->nullVal;
    Tcl_Size i;

    if (TclTypeBinRepr(interp, lk->repr, depth + 1, vis, &reprR) != TCL_OK
	    || reprR == NULL) {
	ERR(interp, "BIN", "%s: the address type %s has no binary "
		"representation", tp->name, lk->repr->name);
	return TCL_ERROR;
    }
    if (target->kind == TCLT_SUM && target->binTag == NULL
	    && target->binLink == NULL && target->nfields == 2) {
	TclType *some = NULL;
	int hasNone = 0;

	for (i = 0; i < target->nfields; i++) {
	    const char *nm = Tcl_GetString(target->fields[i].name != NULL
		    ? target->fields[i].name : target->fields[i].literal);

	    if (strcmp(nm, "some") == 0) {
		some = target->fields[i].type;
	    } else if (strcmp(nm, "none") == 0) {
		hasNone = 1;
	    }
	}
	if (some == NULL || !hasNone) {
	    Tcl_DecrRefCount(reprR);
	    ERR(interp, "BIN", "%s: a link to a sum needs the variants "
		    "{T}some and \"none\"", tp->name);
	    return TCL_ERROR;
	}
	optName = tp->name;
	if (nullText == NULL) {
	    nullText = "0";
	}
	if (TclTypeBinRepr(interp, some, depth + 1, vis, &targR) != TCL_OK) {
	    Tcl_DecrRefCount(reprR);
	    return TCL_ERROR;
	}
    } else {
	/* la cible, avec sa propre décoration (un lien, at...) */

	Tcl_Obj *vis2 = vis;

	if (target->binLink != NULL || target->binAt != NULL
		|| target->binTag != NULL) {
	    if (TclTypeBinRepr(interp, target, depth + 1, vis2, &targR) != TCL_OK) {
		Tcl_DecrRefCount(reprR);
		return TCL_ERROR;
	    }
	} else if (TclTypeBinReprBody(interp, target, depth + 1, vis2, &targR)
		!= TCL_OK) {
	    Tcl_DecrRefCount(reprR);
	    return TCL_ERROR;
	}
    }
    if (targR == NULL) {
	Tcl_DecrRefCount(reprR);
	ERR(interp, "BIN", "%s: the target %s has no binary representation",
		tp->name, target->name);
	return TCL_ERROR;
    }
    r = Tcl_NewListObj(0, NULL);
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj("link", -1));
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(lk->origin, -1));
    Tcl_ListObjAppendElement(NULL, r, reprR);
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
	    nullText != NULL ? nullText : "none", -1));
    Tcl_ListObjAppendElement(NULL, r, targR);
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(optName, -1));
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(
	    lk->ref != NULL ? lk->ref->name : "", -1));
    Tcl_ListObjAppendElement(NULL, r, Tcl_NewStringObj(target->name, -1));
    *objPtr = r;
    return TCL_OK;
}

/* Les noms $x et ${x} cités par EXPR sont-ils tous dans vis ? */

int
TclTypeCheckRefs(
    Tcl_Interp *interp,
    const char *what,
    const char *expr,
    Tcl_Obj *vis)
{
    const char *p;

    for (p = expr; *p != '\0'; p++) {
	const char *q;
	Tcl_Size len, n, i, found = 0;
	Tcl_Obj **v;

	if (*p != '$') {
	    continue;
	}
	q = p + 1;
	if (*q == '{') {
	    const char *close = strchr(q, '}');

	    q++;
	    len = (close != NULL) ? close - q : 0;
	} else {
	    for (len = 0; TclTypeIsNameChar(q[len]); len++) {
		/* vide */
	    }
	}
	if (len == 0) {
	    continue;
	}
	Tcl_ListObjGetElements(NULL, vis, &n, &v);
	for (i = 0; i < n; i++) {
	    Tcl_Size l;
	    const char *nm = Tcl_GetStringFromObj(v[i], &l);

	    if (l == len && memcmp(nm, q, len) == 0) {
		found = 1;
		break;
	    }
	}
	if (!found) {
	    ERR(interp, "BIN", "%s uses $%.*s, which is not a field read "
		    "before it (in this product or an enclosing one)", what,
		    (int) len, q);
	    return TCL_ERROR;
	}
	p = q + len - 1;
    }
    return TCL_OK;
}

/*
 * Annotations locales d'un mot (options -nom, questions nom?, cibles nom!),
 * de la plus récente à la plus ancienne : *words reçoit une liste neuve
 * (refcount 0), *subject le mot sans elles (non possédé : objv, ou un objet
 * gardé par la liste *keep). Rend le nombre d'annotations.
 */
/*
 * v16m : le texte d'une annotation locale peut porter plusieurs options,
 * dans la syntaxe des notes : « , » sépare, « . » descend, « = » donne une
 * valeur, (…) regroupe, "…" cite (substitutions backslash). Chaque option est
 * rendue à plat, son chemin écrit en entier :
 *	{-compact,-strict}	-> -compact  -strict
 *	{-a.(b=1,c="x,y")}	-> -a.b=1  -a.c="x,y"
 * Un texte qui ne suit pas cette syntaxe reste une seule option.
 */
static int
OptToken(const char *s, Tcl_Size *ip, Tcl_Size n)
{
    Tcl_Size i = *ip;

    if (i < n && s[i] == '"') {
	for (i++; i < n && s[i] != '"'; i++) {
	    if (s[i] == '\\' && i + 1 < n) {
		i++;
	    }
	}
	if (i >= n) {
	    return 0;
	}
	*ip = i + 1;
	return 1;
    }
    while (i < n && strchr(",.()=\"", s[i]) == NULL) {
	i++;
    }
    if (i == *ip) {
	return 0;
    }
    *ip = i;
    return 1;
}

static int OptSeq(const char *s, Tcl_Size *ip, Tcl_Size n, Tcl_DString *pre,
	Tcl_Obj *out);

static int
OptItem(const char *s, Tcl_Size *ip, Tcl_Size n, Tcl_DString *pre,
	Tcl_Obj *out)
{
    Tcl_DString path;
    Tcl_Size st = *ip;
    int ok = 1;

    Tcl_DStringInit(&path);
    Tcl_DStringAppend(&path, Tcl_DStringValue(pre), Tcl_DStringLength(pre));
    if (!OptToken(s, ip, n)) {
	Tcl_DStringFree(&path);
	return 0;
    }
    Tcl_DStringAppend(&path, s + st, *ip - st);
    while (*ip < n && s[*ip] == '.') {
	(*ip)++;
	if (*ip < n && s[*ip] == '(') {
	    (*ip)++;
	    Tcl_DStringAppend(&path, ".", 1);
	    ok = OptSeq(s, ip, n, &path, out);
	    if (ok && (*ip >= n || s[*ip] != ')')) {
		ok = 0;
	    }
	    (*ip)++;
	    Tcl_DStringFree(&path);
	    return ok;
	}
	st = *ip;
	if (!OptToken(s, ip, n)) {
	    Tcl_DStringFree(&path);
	    return 0;
	}
	Tcl_DStringAppend(&path, ".", 1);
	Tcl_DStringAppend(&path, s + st, *ip - st);
    }
    if (*ip < n && s[*ip] == '=') {
	(*ip)++;
	st = *ip;
	if (!OptToken(s, ip, n)) {
	    Tcl_DStringFree(&path);
	    return 0;
	}
	Tcl_DStringAppend(&path, "=", 1);
	Tcl_DStringAppend(&path, s + st, *ip - st);
    }
    Tcl_ListObjAppendElement(NULL, out, Tcl_NewStringObj(
	    Tcl_DStringValue(&path), Tcl_DStringLength(&path)));
    Tcl_DStringFree(&path);
    return 1;
}

static int
OptSeq(const char *s, Tcl_Size *ip, Tcl_Size n, Tcl_DString *pre,
	Tcl_Obj *out)
{
    while (1) {
	if (!OptItem(s, ip, n, pre, out)) {
	    return 0;
	}
	if (*ip >= n || s[*ip] != ',') {
	    return 1;
	}
	(*ip)++;
    }
}

static void
SplitOptions(const char *text, Tcl_Obj *out)
{
    Tcl_Obj *items = Tcl_NewListObj(0, NULL);
    Tcl_DString pre;
    Tcl_Size i = 0, n = (Tcl_Size) strlen(text);

    Tcl_IncrRefCount(items);
    Tcl_DStringInit(&pre);
    if (OptSeq(text, &i, n, &pre, items) && i == n) {
	Tcl_Obj **ev;
	Tcl_Size ne, k;

	Tcl_ListObjGetElements(NULL, items, &ne, &ev);
	for (k = 0; k < ne; k++) {
	    Tcl_ListObjAppendElement(NULL, out, ev[k]);
	}
    } else {
	Tcl_ListObjAppendElement(NULL, out, Tcl_NewStringObj(text, -1));
    }
    Tcl_DStringFree(&pre);
    Tcl_DecrRefCount(items);
}

Tcl_Size
TclTypeLocalWords(Tcl_Obj *word, Tcl_Obj **words, Tcl_Obj **subject, TclObjVec *keep)
{
    Tcl_Obj *cur = word, *top = NULL, *rest;
    Tcl_Size n = 0;

    *words = Tcl_NewListObj(0, NULL);
    if (TCL_WORD_P(cur)) {
	/* l'enveloppe de mot (TIP 1 § 3.8) : la préposition, puis le contenu */
	const char *t = Tcl_GetString(TCL_WORD_HEAD(cur));

	if (strpbrk(t, "-?!") != NULL) {
	    SplitOptions(t, *words);
	}
	cur = TCL_WORD_CONTENT(cur);
    }
    while ((rest = TclAnnotPopTop(cur, &top)) != NULL) {
	const char *t = Tcl_GetString(top);

	if (strpbrk(t, "-?!") == NULL) {
	    TclDiscard(rest);
	    break;			/* une note ou un type : pas à nous */
	}
	SplitOptions(t, *words);		/* {-a,-b} (v16m) */
	TclVecAdd(keep, rest);
	cur = rest;
	n++;
    }
    *subject = cur;
    Tcl_ListObjLength(NULL, *words, &n);
    return n;
}

static void
DefWord(const char *s, Tcl_DString *ds)
{
    const char *p;
    int plain = (*s != '\0');

    for (p = s; *p; p++) {
	if (!(isalnum(UCHAR(*p)) || *p == '_' || *p == '-' || *p == '.'
		|| (*p & 0x80))) {
	    plain = 0;
	    break;
	}
    }
    if (plain) {
	Tcl_DStringAppend(ds, s, -1);
	return;
    }
    Tcl_DStringAppend(ds, "\"", 1);
    for (p = s; *p; p++) {
	if (*p == '"' || *p == '\\' || *p == '$' || *p == '[') {
	    Tcl_DStringAppend(ds, "\\", 1);
	}
	Tcl_DStringAppend(ds, p, 1);
    }
    Tcl_DStringAppend(ds, "\"", 1);
}

static void
DefDefault(const TclTypeField *f, Tcl_DString *ds)
{
    if (f->defval != NULL) {
	Tcl_DStringAppend(ds, " ?= ", 4);
	DefWord(Tcl_GetString(f->defval), ds);
    } else if (f->defcmd != NULL) {
	Tcl_DStringAppend(ds, " ?= [", 5);
	Tcl_DStringAppend(ds, Tcl_GetString(f->defcmd), -1);
	Tcl_DStringAppend(ds, "]", 1);
    }
}

static void
DefField(const TclTypeField *f, Tcl_DString *ds)
{
    if (f->type == NULL) {
	Tcl_DStringAppend(ds, "\"", 1);
	if (f->literal != NULL) {
	    Tcl_DStringAppend(ds, Tcl_GetString(f->literal), -1);
	}
	Tcl_DStringAppend(ds, "\"", 1);
	return;
    }
    Tcl_DStringAppend(ds, "{", 1);
    TclTypeDefText(f->type, 2, ds);		/* les accolades du champ suffisent */
    Tcl_DStringAppend(ds, "}", 1);
    if (f->name != NULL) {
	Tcl_DStringAppend(ds, Tcl_GetString(f->name), -1);
    }
    DefDefault(f, ds);
}

void
TclTypeDefText(const TclType *tp, int top, Tcl_DString *ds)
{
    Tcl_Size i;

    if (tp == NULL) {
	Tcl_DStringAppend(ds, "string", 6);
	return;
    }
    if (tp->metaMask != 0) {		/* any, bare, typed... (v17e) */
	Tcl_DStringAppend(ds, tp->name, TCL_AUTO_LENGTH);
	return;
    }
    if (tp->variantOf != NULL && !(top == 1 && tp->nominal)) {
	/* v18b : un type de variante s'écrit S/v (type def S/v : sa charge,
	 * voir TypeDefCmd) */
	Tcl_DStringAppend(ds, tp->name, -1);
	return;
    }
    if (tp->variantOf != NULL) {
	/* v18e : type def chaud temp/celsius : sa définition, temp/celsius
	 * (et la chaîne d'une charge restreinte) */
	const TclType *pl = tp->fields[tp->variantIdx].type;

	Tcl_DStringAppend(ds, tp->variantOf->name, -1);
	Tcl_DStringAppend(ds, "/", 1);
	TclTypeAppendMemberName(ds, TclTypeMemberName(tp, tp->variantIdx));
	if (pl != NULL && pl->variantOf != NULL) {
	    Tcl_DStringAppend(ds, pl->name + strlen(pl->variantOf->name), -1);
	}
	return;
    }
    if (top != 1 && (tp->nominal || tp->reserved)) {
	Tcl_DStringAppend(ds, tp->name, -1);
	return;
    }
    switch (tp->kind) {
    case TCLT_INT:
    case TCLT_DOUBLE:
    case TCLT_STRING:
	if (tp->nominal && tp->under != NULL) {
	    TclTypeDefText(tp->under, 0, ds);	/* type def mm double */
	} else {
	    Tcl_DStringAppend(ds, tp->name, -1);
	}
	return;
    case TCLT_VAR:
	Tcl_DStringAppend(ds, tp->varTyped ? "var(typed)" : "var", -1);
	if (tp->elem != NULL) {
	    Tcl_DStringAppend(ds, ".", 1);
	    TclTypeDefText(tp->elem, 0, ds);
	}
	return;
    case TCLT_LIST:
	if (tp->binDyn != NULL) {
	    Tcl_DStringAppend(ds, tp->name, -1);
	    return;
	}
	Tcl_DStringAppend(ds, "list", 4);
	if (tp->arity >= 0) {
	    char buf[32];

	    snprintf(buf, sizeof(buf), "(%" TCL_SIZE_MODIFIER "d)",
		    tp->arity);
	    Tcl_DStringAppend(ds, buf, -1);
	} else if (tp->lenRange) {	/* v17g */
	    char buf[64];

	    if (tp->lenMax < 0) {
		snprintf(buf, sizeof(buf), "(%" TCL_SIZE_MODIFIER "d:Inf)",
			tp->lenMin);
	    } else {
		snprintf(buf, sizeof(buf), "(%" TCL_SIZE_MODIFIER "d:%"
			TCL_SIZE_MODIFIER "d)", tp->lenMin, tp->lenMax);
	    }
	    Tcl_DStringAppend(ds, buf, -1);
	}
	if (tp->elem != NULL) {
	    Tcl_DStringAppend(ds, ".", 1);
	    TclTypeDefText(tp->elem, 0, ds);
	}
	return;
    case TCLT_DICT:
	Tcl_DStringAppend(ds, "dict", 4);
	if (tp->keyed) {
	    Tcl_DStringAppend(ds, "(", 1);
	    for (i = 0; i < tp->nkeys; i++) {
		if (i > 0) {
		    Tcl_DStringAppend(ds, ", ", 2);
		}
		Tcl_DStringAppend(ds, Tcl_GetString(tp->keys[i].name), -1);
		if (tp->keys[i].optional) {
		    Tcl_DStringAppend(ds, "?", 1);
		}
		if (tp->keys[i].defval != NULL) {
		    Tcl_DStringAppend(ds, "=", 1);
		    DefWord(Tcl_GetString(tp->keys[i].defval), ds);
		}
	    }
	    Tcl_DStringAppend(ds, ")", 1);
	}
	if (tp->elem != NULL) {
	    Tcl_DStringAppend(ds, ".", 1);
	    TclTypeDefText(tp->elem, 0, ds);
	}
	return;
    case TCLT_PRODUCT:
    case TCLT_SUM:
	if (!top) {
	    /* anonyme hors d'un champ : entre accolades */
	    Tcl_DStringAppend(ds, "{", 1);
	}
	for (i = 0; i < tp->nfields; i++) {
	    if (i > 0) {
		Tcl_DStringAppend(ds, tp->kind == TCLT_SUM ? ", " : "; ", 2);
	    }
	    DefField(&tp->fields[i], ds);
	}
	if (!top) {
	    Tcl_DStringAppend(ds, "}", 1);
	}
	return;
    }
    Tcl_DStringAppend(ds, tp->name, -1);
}

/* type def NOM : la définition (NOM peut être S/v, une variante). */
static int
TypeDefShow(Tcl_Interp *interp, Tcl_Obj *nameObj)
{
    Tcl_Size len;
    const char *text = Tcl_GetStringFromObj(nameObj, &len);
    TclType *tp = NULL;
    Tcl_DString ds;

    tp = TclTypeParse(interp, text, len);
    if (tp == NULL) {
	return TCL_ERROR;
    }
    Tcl_DStringInit(&ds);
    if (tp->variantOf != NULL && !tp->nominal) {
	/* S/v : sa charge (P/f est déjà le type du champ) */
	if (tp->fields[tp->variantIdx].type == NULL) {
	    DefField(&tp->fields[tp->variantIdx], &ds);
	} else {
	    TclTypeDefText(tp->fields[tp->variantIdx].type, 1, &ds);
	}
	Tcl_DStringResult(interp, &ds);
	return TCL_OK;
    }
    TclTypeDefText(tp, 1, &ds);
    Tcl_DStringResult(interp, &ds);
    return TCL_OK;
}

/* v16o : dans le message d'erreur de l'interpréteur, le nom canonique d'un
 * type anonyme (prod<cible:string;…>) remplacé par un nom lisible (S.v). */
void
TclTypeResultRename(Tcl_Interp *interp, const char *from, const char *to)
{
    Tcl_Obj *old, *r;
    const char *src, *p;
    Tcl_Size fl;

    if (interp == NULL || from == NULL || from[0] == '\0') {
	return;
    }
    old = Tcl_GetObjResult(interp);
    src = Tcl_GetString(old);
    if (strstr(src, from) == NULL) {
	return;
    }
    Tcl_IncrRefCount(old);
    fl = (Tcl_Size) strlen(from);
    r = Tcl_NewObj();
    while ((p = strstr(src, from)) != NULL) {
	Tcl_AppendToObj(r, src, p - src);
	Tcl_AppendToObj(r, to, -1);
	src = p + fl;
    }
    Tcl_AppendToObj(r, src, -1);
    Tcl_SetObjResult(interp, r);
    Tcl_DecrRefCount(old);
}

/*
 * v18g : type match T VALEUR : comment la valeur entre dans T.
 *   auto     : set {T}x $valeur l'accepte (même type, élargissement,
 *              valeur nue valide, prédicat tenu, variante de la somme) ;
 *   cast     : seul type cast T $valeur l'accepte (règle, famille,
 *              variante, troncature) ;
 *   mismatch : ni l'un ni l'autre.
 * Les deux essais sont les chemins réels (TclTypedConform, puis celui de
 * type cast) : la réponse ne peut pas contredire ce que feront set et
 * type cast. Un prédicat ou une règle sont donc évalués ; leur résultat
 * est jeté, la valeur n'est jamais modifiée.
 */
static int
TypeMatchCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    TclType *tp;
    Tcl_Obj *res, *pushed;
    Tcl_InterpState st;
    const char *tt, *word;
    Tcl_Size tl;
    int rc;

    if (objc != 4) {
	Tcl_WrongNumArgs(interp, 2, objv, "type value");
	return TCL_ERROR;
    }
    tt = Tcl_GetStringFromObj(objv[2], &tl);
    tp = TclTypeParse(interp, tt, tl);
    if (tp == NULL) {
	return TCL_ERROR;
    }
    st = Tcl_SaveInterpState(interp, TCL_OK);
    res = TclTypedConform(interp, tp, objv[3]);
    if (res != NULL) {
	Tcl_IncrRefCount(res);
	Tcl_DecrRefCount(res);
	word = "auto";
    } else {
	res = NULL;
	pushed = TclAnnotPush(objv[3], objv[2]);
	Tcl_IncrRefCount(pushed);
	rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &res);
	if (rc == TCL_OK && res != NULL) {
	    Tcl_SetObjResult(interp, res);	/* libéré par la restauration */
	}
	Tcl_DecrRefCount(pushed);
	word = (rc == TCL_OK) ? "cast" : "mismatch";
    }
    Tcl_RestoreInterpState(interp, st);
    Tcl_SetObjResult(interp, Tcl_NewStringObj(word, -1));
    return TCL_OK;
}

static int
TypeIsCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    Tcl_Obj *words, *subject, *q;
    TclObjVec keep = {NULL, 0, 0};
    Tcl_Size n;
    int rc = TCL_ERROR;

    if (objc == 4) {
	/* v18f : type is T VALEUR, comme string is : la valeur est-elle de
	 * type T ? (une valeur typée : son type entre dans T ; nue : elle y
	 * serait valide) */
	int r = 0;

	if (TclTypeIsValueTest(interp, objv[2], objv[3], &r) != TCL_OK) {
	    return TCL_ERROR;
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(r));
	return TCL_OK;
    }
    if (objc != 3) {
	Tcl_WrongNumArgs(interp, 2, objv, "{question?}type|value, or type value");
	return TCL_ERROR;
    }
    n = TclTypeLocalWords(objv[2], &words, &subject, &keep);
    Tcl_IncrRefCount(words);
    if (n != 1) {
	ERR(interp, "IS", "type is takes one question: type is {compact?}T "
		"or type is {compact?}$value");
	goto done;
    }
    Tcl_ListObjIndex(NULL, words, 0, &q);
    if (strcmp(Tcl_GetString(q), "compact?") == 0) {
	Tcl_Obj *content = NULL;
	TclType *tp = NULL;

	/*
	 * Une annotation locale sur une valeur ne garde que son contenu
	 * ({compact?}$P : le contenu V de P). Un contenu en cases : la valeur
	 * est compacte. Sinon, un nom de type : le type le demande-t-il
	 * (type def {-compact}T) ? Sinon une valeur ordinaire : 0.
	 */
	if (TclAnnotInfo(subject, &content, &tp, NULL, NULL) == 1) {
	    subject = content;
	}
	if (TclIsCompact(subject)) {
	    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(1));
	} else {
	    Tcl_Size tl;
	    const char *tt = Tcl_GetStringFromObj(subject, &tl);
	    Tcl_InterpState st = Tcl_SaveInterpState(interp, TCL_OK);

	    tp = (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;
	    Tcl_RestoreInterpState(interp, st);
	    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(tp != NULL
		    && tp->compactWanted));
	}
	rc = TCL_OK;
    } else if (strcmp(Tcl_GetString(q), "sum?") == 0
	    || strcmp(Tcl_GetString(q), "enum?") == 0) {
	/* v17z : type is {sum?}X, {enum?}X : X un type, ou une valeur
	 * annotée (son type) ; une énumération n'a que des littéraux */
	TclType *tp = NULL;
	Tcl_Size i;
	int yes, st = 0, vv = -1;
	Tcl_Obj *cc = NULL;

	if (TclIsAnnotated(subject) && (TclAnnotResolve(NULL, subject, NULL,
		&st, &tp, &vv, &cc) != TCL_OK || st != TCLA_TYPED)) {
	    tp = NULL;
	}
	if (tp == NULL) {
	    Tcl_Size tl;
	    const char *tt = Tcl_GetStringFromObj(subject, &tl);

	    tp = TclTypeParseTypeOrVariant(interp, tt, tl);
	    if (tp == NULL) {
		goto done;
	    }
	}
	while (tp->kind != TCLT_SUM && tp->under != NULL) {
	    tp = tp->under;
	}
	yes = (tp->kind == TCLT_SUM);
	if (yes && Tcl_GetString(q)[0] == 'e') {
	    for (i = 0; i < tp->nfields && yes; i++) {
		yes = (tp->fields[i].type == NULL);
	    }
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(yes));
	rc = TCL_OK;
    } else if (strcmp(Tcl_GetString(q), "union?") == 0) {
	/* v16w : type is {union?}S : 1 si S est une union ("|"). */
	Tcl_Size tl;
	const char *tt = Tcl_GetStringFromObj(subject, &tl);
	TclType *tp = (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;

	if (tp == NULL) {
	    goto done;
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(tp->kind == TCLT_SUM
		&& tp->sumMode == TCLT_SUM_UNION));
	rc = TCL_OK;
    } else if (strcmp(Tcl_GetString(q), "disjoint?") == 0) {
	/* v16m : type is {disjoint?}S : les paires de variantes de la somme
	 * S qui peuvent accepter une même valeur (vide : disjointe). */
	Tcl_Size tl;
	const char *tt = Tcl_GetStringFromObj(subject, &tl);
	TclType *tp = (tl > 0) ? TclTypeParse(interp, tt, tl) : NULL;

	if (tp == NULL) {
	    goto done;
	}
	if (tp->kind != TCLT_SUM) {
	    ERR(interp, "IS", "type is {disjoint?}: %s is not a sum", tp->name);
	    goto done;
	}
	Tcl_SetObjResult(interp, TclTypeSumOverlaps(tp));
	rc = TCL_OK;
    } else {
	ERR(interp, "IS", "unknown question \"%s\": must be compact?, "
		"disjoint?, enum?, sum? or union?", Tcl_GetString(q));
    }
  done:
    Tcl_DecrRefCount(words);
    TclVecFree(&keep);
    return rc;
}

/*
 * type forget T ?T ...? : l'interpréteur oublie la définition de ces types.
 * Le nom est libre ensuite (un nouveau type def est permis). Les types ne
 * sont jamais libérés (d->all) : les valeurs et les variables déjà typées
 * gardent l'ancienne définition, un type distinct du nouveau de même nom.
 * Refus : un type intégré, un nom inconnu, un type dont se sert un autre
 * type nommé qui n'est pas oublié dans le même appel.
 */

/* Le nom k mentionne-t-il le type "name" (borné à gauche et à droite) ? */
static int
ForgetMentions(const char *k, const char *name)
{
    Tcl_Size len = (Tcl_Size) strlen(name);
    const char *p = k;

    while ((p = strstr(p, name)) != NULL) {
	if ((p == k || !TclTypeIsNameChar((unsigned char) p[-1]))
		&& !TclTypeIsNameChar((unsigned char) p[len])) {
	    return 1;
	}
	p++;
    }
    return 0;
}

/* tp atteint-il un des types de "doomed" (sans passer par un nom) ? */
static int
ForgetReaches(TclType *tp, TclType **doomed, Tcl_Size nd)
{
    Tcl_HashTable seen;
    TclType **stack = NULL;
    Tcl_Size top = 0, cap = 0, i;
    int found = 0, isNew;

#define FORGET_PUSH(t) do {						\
	TclType *t_ = (t);						\
	if (t_ != NULL) {						\
	    Tcl_CreateHashEntry(&seen, (char *) t_, &isNew);		\
	    if (isNew) {						\
		if (top == cap) {					\
		    cap = cap ? 2 * cap : 16;				\
		    stack = (TclType **) Tcl_Realloc(stack,		\
			    cap * sizeof(TclType *));			\
		}							\
		stack[top++] = t_;					\
	    }								\
	}								\
    } while (0)

    Tcl_InitHashTable(&seen, TCL_ONE_WORD_KEYS);
    FORGET_PUSH(tp);
    while (top > 0 && !found) {
	TclType *t = stack[--top];

	for (i = 0; i < nd; i++) {
	    if (t == doomed[i] && t != tp) {
		found = 1;
	    }
	}
	FORGET_PUSH(t->under);
	FORGET_PUSH(t->key);
	FORGET_PUSH(t->elem);
	FORGET_PUSH(t->binAtBody);
	FORGET_PUSH(t->binBase);
	if (t->binLink != NULL) {
	    FORGET_PUSH(t->binLink->repr);
	    FORGET_PUSH(t->binLink->target);
	}
	if (t->binDyn != NULL) {
	    FORGET_PUSH(t->binDyn->pre);
	}
	for (i = 0; i < t->nfields; i++) {
	    FORGET_PUSH(t->fields[i].type);
	}
    }
#undef FORGET_PUSH
    Tcl_Free(stack);
    Tcl_DeleteHashTable(&seen);
    return found;
}

/* Supprime de la table "tab" (clés chaîne) les entrées dont la clé mentionne
 * un des noms : un segment entre \1 (instances, conversions), ou un nom
 * n'importe où dans la clé (canon). ownsObj : la valeur est un Tcl_Obj compté. */
enum { FORGET_ANY, FORGET_SEGMENTS };

static void
ForgetKeys(Tcl_HashTable *tab, Tcl_Obj *const names[], Tcl_Size n, int how,
	int ownsObj)
{
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;
    char **doomed = NULL;
    Tcl_Size nk = 0, capk = 0, i, j;

    for (hPtr = Tcl_FirstHashEntry(tab, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	const char *k = (const char *) Tcl_GetHashKey(tab, hPtr);
	int hit = 0;

	for (j = 0; j < n && !hit; j++) {
	    const char *nm = Tcl_GetString(names[j]);

	    if (how == FORGET_ANY) {
		hit = ForgetMentions(k, nm);
	    } else {
		/* segments séparés par \1 : l'un d'eux est le nom */
		const char *p = k;

		while (!hit) {
		    const char *e = strchr(p, '\1');
		    Tcl_Size l = e ? (Tcl_Size) (e - p) : (Tcl_Size) strlen(p);

		    hit = (l == (Tcl_Size) strlen(nm)
			    && strncmp(p, nm, (size_t) l) == 0);
		    if (e == NULL) {
			break;
		    }
		    p = e + 1;
		}
	    }
	}
	if (hit) {
	    if (nk == capk) {
		capk = capk ? 2 * capk : 8;
		doomed = (char **) Tcl_Realloc(doomed, capk * sizeof(char *));
	    }
	    doomed[nk++] = TclTypeDupStr(k, (Tcl_Size) strlen(k));
	}
    }
    for (i = 0; i < nk; i++) {
	hPtr = Tcl_FindHashEntry(tab, doomed[i]);
	if (hPtr != NULL) {
	    if (ownsObj) {
		/* converts : la lambda est comptée */
		Tcl_DecrRefCount((Tcl_Obj *) Tcl_GetHashValue(hPtr));
	    }
	    Tcl_DeleteHashEntry(hPtr);
	}
	Tcl_Free(doomed[i]);
    }
    Tcl_Free(doomed);
}

static int
TypeForgetCmd(Tcl_Interp *interp, TypeData *d, Tcl_Size n,
	Tcl_Obj *const names[])
{
    TclType **doomed;
    Tcl_HashSearch search;
    Tcl_HashEntry *hPtr;
    Tcl_Size i, j;

    doomed = (TclType **) Tcl_Alloc((n > 0 ? n : 1) * sizeof(TclType *));
    for (i = 0; i < n; i++) {
	const char *nm = Tcl_GetString(names[i]);

	doomed[i] = NULL;
	hPtr = Tcl_FindHashEntry(&d->names, nm);
	if (hPtr != NULL) {
	    TclType *tp = (TclType *) Tcl_GetHashValue(hPtr);

	    if (tp == NULL || tp->reserved || TclTypeIsAny(tp)
		    || tp == d->tInt || tp == d->tDouble || tp == d->tString
		    || tp == d->tList || tp == d->tDict || tp == d->tVar) {
		ERR(interp, "NAME", "type \"%s\" is built in: it cannot be "
			"forgotten", nm);
		Tcl_Free(doomed);
		return TCL_ERROR;
	    }
	    doomed[i] = tp;
	} else if (Tcl_FindHashEntry(&d->generics, nm) == NULL) {
	    ERR(interp, "UNKNOWN", "type \"%s\" is not defined", nm);
	    Tcl_Free(doomed);
	    return TCL_ERROR;
	}
    }

    /*
     * Un autre type nommé, qui reste, se sert-il d'un type oublié ? Un alias
     * (même TclType sous un autre nom) n'est pas un usage : il garde le type.
     */
    for (hPtr = Tcl_FirstHashEntry(&d->names, &search); hPtr != NULL;
	    hPtr = Tcl_NextHashEntry(&search)) {
	const char *k = (const char *) Tcl_GetHashKey(&d->names, hPtr);
	TclType *tp = (TclType *) Tcl_GetHashValue(hPtr);
	int listed = 0;

	if (tp == NULL || tp->reserved) {
	    continue;
	}
	for (j = 0; j < n; j++) {
	    if (strcmp(k, Tcl_GetString(names[j])) == 0 || tp == doomed[j]) {
		listed = 1;
	    }
	}
	if (!listed && ForgetReaches(tp, doomed, n)) {
	    for (j = 0; j < n; j++) {
		if (doomed[j] != NULL && ForgetReaches(tp, doomed + j, 1)) {
		    break;
		}
	    }
	    ERR(interp, "INUSE", "type \"%s\" is used by type \"%s\": forget "
		    "both (type forget %s %s)",
		    j < n ? Tcl_GetString(names[j]) : "?", k, k,
		    j < n ? Tcl_GetString(names[j]) : "?");
	    Tcl_Free(doomed);
	    return TCL_ERROR;
	}
    }

    for (i = 0; i < n; i++) {
	const char *nm = Tcl_GetString(names[i]);

	hPtr = Tcl_FindHashEntry(&d->names, nm);
	if (hPtr != NULL) {
	    Tcl_DeleteHashEntry(hPtr);
	}
	hPtr = Tcl_FindHashEntry(&d->generics, nm);
	if (hPtr != NULL) {
	    /*
	     * La famille reste utilisée par ses instances (->family) : elle
	     * est rangée sous une clé qui ne peut pas être un nom (\1), et
	     * libérée avec les autres par TclTypesFreeGenerics.
	     */
	    void *gen = Tcl_GetHashValue(hPtr);
	    char key[64];
	    int isNew;

	    snprintf(key, sizeof(key), "\1forgotten\1%p", gen);
	    Tcl_DeleteHashEntry(hPtr);
	    Tcl_SetHashValue(Tcl_CreateHashEntry(&d->generics, key, &isNew),
		    gen);
	}
    }
    ForgetKeys(&d->instances, names, n, FORGET_SEGMENTS, 0);
    ForgetKeys(&d->converts, names, n, FORGET_SEGMENTS, 1);
    ForgetKeys(&d->canon, names, n, FORGET_ANY, 0);
    Tcl_Free(doomed);
    TclTypesBump(d);
    return TCL_OK;
}

/*
 * type repeat T N ?valeur? (v17t) : une liste list.T de N fois la valeur ;
 * type repeat -into L N ?valeur? : une valeur de type L (son élément ; une
 * longueur fixée par L est vérifiée). Par défaut, le zéro de l'élément (0,
 * ou 0.0 pour un flottant ; demandé sinon). La valeur est vérifiée une
 * fois ; toujours en cases quand l'élément en a une forme : codée une fois
 * et recopiée par blocs (TclCompactRepeat). Sinon la même valeur partagée.
 */
static int
TypeRepeatCmd(Tcl_Interp *interp, Tcl_Size objc, Tcl_Obj *const objv[])
{
    TclType *tp, *et;
    Tcl_Size n, len, k;
    const char *tn;
    Tcl_Obj *v, *c = NULL, *content = NULL, *res = NULL, *z = NULL;
    int rc = TCL_ERROR;

    int into = (objc >= 3 && strcmp(Tcl_GetString(objv[2]), "-into") == 0);

    if (into) {
	objv++;
	objc--;			/* -into L : L à la place de T */
    }
    if (objc != 4 && objc != 5) {
	Tcl_SetObjResult(interp, Tcl_NewStringObj("wrong # args: should be "
		"\"type repeat type count ?value?\" or \"type repeat -into "
		"listType count ?value?\"", -1));
	Tcl_SetErrorCode(interp, "TCL", "WRONGARGS", (char *) NULL);
	return TCL_ERROR;
    }
    tn = Tcl_GetStringFromObj(objv[2], &len);
    if ((tp = TclTypeParse(interp, tn, len)) == NULL) {
	return TCL_ERROR;
    }
    if (!into) {
	et = tp;
	if ((tp = TclTypeListOf(interp, et)) == NULL) {
	    return TCL_ERROR;
	}
    } else if (tp->kind != TCLT_LIST || (et = tp->elem) == NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"type repeat: \"%s\" is not a list type", tn));
	return TCL_ERROR;
    }
    if (Tcl_GetSizeIntFromObj(interp, objv[3], &n) != TCL_OK) {
	return TCL_ERROR;
    }
    if (n < 0) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"type repeat: bad count \"%s\"", Tcl_GetString(objv[3])));
	return TCL_ERROR;
    }
    if ((tp->arity >= 0 && n != tp->arity) || (tp->lenRange
	    && (n < tp->lenMin || (tp->lenMax >= 0 && n > tp->lenMax)))) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		"type repeat: %" TCL_SIZE_MODIFIER "d elements do not fit "
		"in %s", n, tn));
	return TCL_ERROR;
    }
    if (objc == 5) {
	v = objv[4];
    } else {
	/* le zéro d'un élément numérique : refuse un mot, accepte 0 */
	Tcl_Obj *w = Tcl_NewStringObj("x", 1), *h = Tcl_NewStringObj("0.5", 3);

	Tcl_IncrRefCount(w);
	Tcl_IncrRefCount(h);
	z = Tcl_NewStringObj("0", 1);
	Tcl_IncrRefCount(z);
	if (TclTypeValidate(NULL, et, w, -1, NULL) == TCL_OK
		|| TclTypeValidate(NULL, et, z, -1, NULL) != TCL_OK) {
	    Tcl_DecrRefCount(w);
	    Tcl_DecrRefCount(h);
	    Tcl_SetObjResult(interp, Tcl_ObjPrintf(
		    "type repeat: a value is needed for elements of type %s",
		    et->name));
	    goto done;
	}
	if (TclTypeValidate(NULL, et, h, -1, NULL) == TCL_OK) {
	    Tcl_DecrRefCount(z);
	    z = Tcl_NewStringObj("0.0", 3);
	    Tcl_IncrRefCount(z);
	}
	Tcl_DecrRefCount(w);
	Tcl_DecrRefCount(h);
	v = z;
    }
    if ((c = TclTypedConform(interp, et, v)) == NULL) {
	Tcl_SetObjResult(interp, Tcl_ObjPrintf("type repeat: value: %s",
		Tcl_GetString(Tcl_GetObjResult(interp))));
	goto done;
    }
    Tcl_IncrRefCount(c);
    content = TclCompactRepeat(tp, c, n);
    if (content != NULL) {
	res = TclNewAnnotatedOwn(content, TclTypeRefFor(interp, tp, -1));
    } else {
	/* des objets : la même valeur partagée, la liste mise au type L
	 * (éléments identiques : vérifiés une fois, TclTypeValidateG) */
	Tcl_Obj **ev = NULL, *lst, *cc, *bare = NULL;
	TclType *at = NULL;

	if (TclIsAnnotated(c) && TclAnnotNotes(c) == NULL
		&& TclAnnotInfo(c, &bare, &at, NULL, NULL) == 1 && at == et
		&& bare != NULL && !TclIsAnnotated(bare)) {
	    /* l'élément de son propre type, sans notes : son contenu nu,
	     * comme dans une liste typée */
	    Tcl_IncrRefCount(bare);
	    Tcl_DecrRefCount(c);
	    c = bare;
	}
	if (n > 0) {
	    ev = (Tcl_Obj **) Tcl_Alloc(sizeof(Tcl_Obj *) * (size_t) n);
	    for (k = 0; k < n; k++) {
		ev[k] = c;
	    }
	}
	lst = Tcl_NewListObj(n, ev);
	if (ev != NULL) {
	    Tcl_Free(ev);
	}
	Tcl_IncrRefCount(lst);
	if (!TclIsAnnotated(c)) {
	    /* un élément nu, déjà vérifié, et la longueur aussi : la liste
	     * neuve prise telle quelle */
	    res = TclNewAnnotatedOwn(lst, TclTypeRefFor(interp, tp, -1));
	    Tcl_DecrRefCount(lst);
	    goto set;
	}
	cc = TclTypedConform(interp, tp, lst);
	if (cc == NULL) {
	    Tcl_DecrRefCount(lst);
	    goto done;
	}
	if (cc == lst && lst->refCount == 1 && TclIsAnnotated(cc) == 0) {
	    /* la liste neuve, à nous seuls : prise telle quelle */
	    res = TclNewAnnotatedOwn(lst, TclTypeRefFor(interp, tp, -1));
	    Tcl_DecrRefCount(lst);
	} else {
	    Tcl_IncrRefCount(cc);
	    res = TclNewAnnotated(interp, tp, -1, cc);
	    Tcl_DecrRefCount(cc);
	    Tcl_DecrRefCount(lst);
	}
    }
  set:
    Tcl_SetObjResult(interp, res);
    rc = TCL_OK;
  done:
    if (c != NULL) {
	Tcl_DecrRefCount(c);
    }
    if (z != NULL) {
	Tcl_DecrRefCount(z);
    }
    return rc;
}

int
TclTypeObjCmd(void *clientData, Tcl_Interp *interp, Tcl_Size objc,
	Tcl_Obj *const objv[])
{
    TypeData *d = (TypeData *) clientData;
    const char *sub;

    if (objc < 2) {
	Tcl_WrongNumArgs(interp, 1, objv, "subcommand ?arg ...?");
	return TCL_ERROR;
    }
    if (objc == 2) {
	/* type {T}mot (v16m) : le cast explicite ; la commande reçoit le mot
	 * et résout son annotation. */
	Tcl_Obj *res = NULL;
	int urc = TclTypeCastWordUnfold(interp, objv[1]);	/* v16r : {*}T, {**}T */

	if (urc != TCL_CONTINUE) {
	    return urc;
	}
	switch (TclAnnotCastWord(interp, objv[1], &res)) {
	case TCL_OK:
	    Tcl_SetObjResult(interp, res);
	    return TCL_OK;
	case TCL_ERROR:
	    return TCL_ERROR;
	}
    }
    sub = Tcl_GetString(objv[1]);
    if (strcmp(sub, "def") == 0 || strcmp(sub, "define") == 0
	    || strcmp(sub, "alias") == 0) {
	int isAlias = (strcmp(sub, "alias") == 0), compact = 0, rc;
	Tcl_Obj *words, *nameObj, **wv;
	TclObjVec keep = {NULL, 0, 0};
	Tcl_Size nw, k;

	if (objc == 3 && !isAlias) {
	    return TypeDefShow(interp, objv[2]);	/* v16o */
	}
	if (objc > 4 && !isAlias) {
	    return TclTypeDefForms(interp, d, objc, objv);	/* 24/11 */
	}
	if (objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, isAlias ? "name definition"
		    : "name ?definition?");
	    return TCL_ERROR;
	}
	/* type def {-compact}T ... : options sur le nom du type */
	TclTypeLocalWords(objv[2], &words, &nameObj, &keep);
	Tcl_IncrRefCount(words);
	Tcl_ListObjGetElements(NULL, words, &nw, &wv);
	for (k = 0; k < nw; k++) {
	    const char *w = Tcl_GetString(wv[k]);

	    const char *dot = strchr(w, '.'), *eq = strchr(w, '=');
	    size_t base = dot ? (size_t) (dot - w)
		    : eq ? (size_t) (eq - w) : strlen(w);

	    if (!isAlias && (dot != NULL || eq != NULL)
		    && base == 8 && strncmp(w, "-compact", 8) == 0) {
		ERR(interp, "OPTION", "type def: option {%.*s} takes no "
			"sub-option or value: {%s}", (int) base, w, w);
		Tcl_DecrRefCount(words);
		TclVecFree(&keep);
		return TCL_ERROR;
	    }
	    if (strcmp(w, "-compact") == 0 && !isAlias) {
		compact = 1;
	    } else if ((strcmp(w, "-strict") == 0
		    || strcmp(w, "-deduce") == 0) && !isAlias) {
		/* v16w : il n'y a plus de régimes de somme */
		ERR(interp, "OPTION", "type def: {%s} is gone: a sum (\",\") "
			"always writes its variant in its value (v 5), and a "
			"union (\"|\") must be disjoint, so nothing is ever "
			"guessed", w);
		Tcl_DecrRefCount(words);
		TclVecFree(&keep);
		return TCL_ERROR;
	    } else {
		ERR(interp, "OPTION", "type %s: unknown option {%s}%s", sub, w,
			isAlias ? " (an alias is not a new type: it takes no "
			"option)" : ": must be {-compact}");
		Tcl_DecrRefCount(words);
		TclVecFree(&keep);
		return TCL_ERROR;
	    }
	}
	Tcl_DecrRefCount(words);
	if (compact && strchr(Tcl_GetString(nameObj), '(') != NULL) {
	    ERR(interp, "OPTION", "type def {-compact}: not yet for a type "
		    "family (%s)", Tcl_GetString(nameObj));
	    TclVecFree(&keep);
	    return TCL_ERROR;
	}
	{
	    /* v16u : le nom sous lequel le type est rangé (::geom::point) */
	    Tcl_DString qd;

	    if (TclTypesQualify(interp, d, Tcl_GetString(nameObj), &qd)
		    != TCL_OK) {
		TclVecFree(&keep);
		return TCL_ERROR;
	    }
	    nameObj = Tcl_NewStringObj(Tcl_DStringValue(&qd),
		    Tcl_DStringLength(&qd));
	    Tcl_DStringFree(&qd);
	    TclVecAdd(&keep, nameObj);
	}
	rc = TypeDefine(interp, d, nameObj, objv[3], isAlias);
	if (rc == TCL_OK && compact) {
	    const char *nm = Tcl_GetString(nameObj);
	    Tcl_HashEntry *h = Tcl_FindHashEntry(&d->names, nm);
	    TclType *tp = (h != NULL) ? (TclType *) Tcl_GetHashValue(h) : NULL;

	    /*
	     * Une liste dont les éléments ont une disposition en cases, ou un
	     * produit qui en a une : toute liste de ce produit sera en cases
	     * (comme une struct C), y compris dans le champ d'un autre produit.
	     */
	    if (tp == NULL || !((tp->kind == TCLT_LIST && tp->elem != NULL
		    && TclCompactLayoutOf(tp->elem) != NULL)
		    || (tp->kind == TCLT_PRODUCT
		    && TclCompactLayoutOf(tp) != NULL))) {
		ERR(interp, "COMPACT", "type def {-compact}%s: only a list of "
			"fixed-size scalars (int(s,n), int(u,n) with n = 8, 16, "
			"32 or 64, double, double(32|64)), of products of them or of "
			"fixed-size lists list(n) of them (at most 4096 parts per "
			"element), or such a product, "
			"can be compact, not %s", nm,
			tp != NULL ? tp->name : "?");
		if (h != NULL) {
		    Tcl_DeleteHashEntry(h);	/* la définition est annulée */
		    d->gen++;
		}
		rc = TCL_ERROR;
	    } else {
		tp->compactWanted = 1;
	    }
	}
	if (rc == TCL_OK) {
	    /*
	     * v18m : le type est complet (forme compacte comprise) : son
	     * profil se calcule maintenant, une fois pour toutes.
	     */
	    Tcl_HashEntry *h = Tcl_FindHashEntry(&d->names,
		    Tcl_GetString(nameObj));

	    if (h != NULL) {
		(void) TclTypeProfileOf((TclType *) Tcl_GetHashValue(h));
	    }
	}
	TclVecFree(&keep);
	return rc;
    }
    if (strcmp(sub, "forget") == 0) {
	{
	    /* v16u : chaque nom résolu en son nom rangé (::geom::point) */
	    Tcl_Size i, n = objc - 2;
	    Tcl_Obj **keys = (Tcl_Obj **) Tcl_Alloc(
		    (n > 0 ? n : 1) * sizeof(Tcl_Obj *));
	    int rc;

	    for (i = 0; i < n; i++) {
		const char *nm = Tcl_GetString(objv[i + 2]);
		Tcl_HashEntry *h = TclTypesFindName(interp, d, &d->names, nm,
			-1, NULL, NULL);
		Tcl_HashTable *t = &d->names;

		if (h == NULL) {
		    h = TclTypesFindName(interp, d, &d->generics, nm, -1, NULL,
			    NULL);
		    t = &d->generics;
		}
		keys[i] = (h != NULL) ? Tcl_NewStringObj(
			(const char *) Tcl_GetHashKey(t, h), TCL_AUTO_LENGTH)
			: objv[i + 2];
		Tcl_IncrRefCount(keys[i]);
	    }
	    rc = TypeForgetCmd(interp, d, n, keys);
	    for (i = 0; i < n; i++) {
		Tcl_DecrRefCount(keys[i]);
	    }
	    Tcl_Free(keys);
	    return rc;
	}
    }
    if (strcmp(sub, "convert") == 0) {
	if (objc != 5) {
	    Tcl_WrongNumArgs(interp, 2, objv, "from to lambda");
	    return TCL_ERROR;
	}
	return TypeConvertCmd(interp, d, objv[2], objv[3], objv[4]);
    }
    if (strcmp(sub, "get") == 0) {
	return TypeGetCmd(interp, objc, objv);
    }
    if (strcmp(sub, "export") == 0) {
	/* type {c!}export T ... : la cible est une annotation locale sur le
	 * verbe */
	Tcl_Obj *words, *verb, *tg;
	TclObjVec keep = {NULL, 0, 0};
	Tcl_Size nw;
	int rc = TCL_ERROR;

	nw = TclTypeLocalWords(objv[1], &words, &verb, &keep);
	Tcl_IncrRefCount(words);
	if (nw != 1) {
	    ERR(interp, "EXPORT", "type export needs one target: "
		    "type {c!}export T ?T ...?");
	} else {
	    const char *t;

	    Tcl_ListObjIndex(NULL, words, 0, &tg);
	    t = Tcl_GetString(tg);
	    if (strcmp(t, "c!") == 0) {
		rc = TclTypeCCmd(interp, objc, objv);
	    } else if (strcmp(t, "llvm!") == 0) {
		ERR(interp, "EXPORT", "type export: the target llvm! is not "
			"available yet: must be c!");
	    } else {
		ERR(interp, "EXPORT", "type export: unknown target {%s}: must be "
			"c!", t);
	    }
	}
	Tcl_DecrRefCount(words);
	TclVecFree(&keep);
	return rc;
    }
    if (strcmp(sub, "is") == 0) {
	return TypeIsCmd(interp, objc, objv);
    }
    if (strcmp(sub, "cast") == 0) {
	/*
	 * type cast T valeur : le résolveur d'un constructeur, sans
	 * variable. T est empilé sur la valeur, puis la pile est résolue
	 * comme dans "set y {T}$valeur".
	 */
	Tcl_Obj *pushed, *res = NULL;
	int rc;

	if (objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "type value");
	    return TCL_ERROR;
	}
	{
	    Tcl_Size tl;
	    const char *tt = Tcl_GetStringFromObj(objv[2], &tl);

	    if (TclTypeParse(interp, tt, tl) == NULL) {
		/* S.v : une variante d'une somme (comme {S/v}$x). */
		const char *dot = strrchr(tt, '/');
		TclType *sum = (dot != NULL && dot > tt)
			? TclTypeParse(interp, tt, dot - tt) : NULL;

		if (sum == NULL || sum->kind != TCLT_SUM
			|| TclTypeFieldIndex(sum, dot + 1) < 0) {
		    (void) TclTypeParse(interp, tt, tl);	/* le message */
		    return TCL_ERROR;
		}
		Tcl_ResetResult(interp);
	    }
	}
	pushed = TclAnnotPush(objv[3], objv[2]);
	Tcl_IncrRefCount(pushed);
	rc = TclAnnotSettle(interp, pushed, NULL, TCLA_SETTLE_CAST, &res);
	if (rc == TCL_OK) {
	    Tcl_SetObjResult(interp, res);
	}
	Tcl_DecrRefCount(pushed);
	return rc;
    }
    if (strcmp(sub, "match") == 0) {
	return TypeMatchCmd(interp, objc, objv);	/* v18g */
    }
    if (strcmp(sub, "var") == 0) {
	if (objc != 3) {
	    Tcl_WrongNumArgs(interp, 2, objv, "varName");
	    return TCL_ERROR;
	}
	return TclTypedVarTypeOf(interp, objv[2]);	/* v18h */
    }
    if (strcmp(sub, "deref") == 0) {
	return TypeDerefCmd(interp, objc, objv);
    }
    if (strcmp(sub, "unfold") == 0) {
	return TypeUnfoldCmd(interp, objc, objv);	/* 17 déc. */
    }
    if (strcmp(sub, "fold") == 0) {
	return TypeFoldCmd(interp, objc, objv);		/* 17 déc. */
    }
    if (strcmp(sub, "sweep") == 0) {
	return TypeSweepCmd(interp, objc, objv);	/* 17 déc. */
    }
    if (strcmp(sub, "meta") == 0) {
	return TclTypeMetaCmd(interp, objc, objv);	/* v17e */
    }
    if (strcmp(sub, "canonic") == 0) {
	return TclTypeCanonicCmd(interp, objc, objv);	/* v17c */
    }
    if (strcmp(sub, "parse") == 0) {
	return TclTypeParseCmd(interp, objc, objv);	/* v17c */
    }
    if (strcmp(sub, "proc") == 0) {
	return TclTypeProcCmd(interp, objc, objv);	/* v16p */
    }
    if (strcmp(sub, "call") == 0) {
	return TclTypeCallCmd(interp, objc, objv);	/* v16z */
    }
    if (strcmp(sub, "binary") == 0) {
	return TclTypeBinaryCmd(interp, objc, objv);
    }
    if (strcmp(sub, "debug") == 0) {
	return TclTypeDebugCmd(interp, objc, objv);	/* v16y */
    }
    if (strcmp(sub, "map") == 0) {
	return TclTypeMapUser(interp, objc, objv);	/* 23/11, v17y */
    }
    if (strcmp(sub, "repeat") == 0) {
	return TypeRepeatCmd(interp, objc, objv);	/* v17t */
    }
    if (strcmp(sub, "ops") == 0) {
	/* 23/11 : type ops TYPE : la spécialisation choisie pour TYPE (son
	 * nom), ou rien si TYPE n'a que le chemin général */
	TclType *tp;
	const char *w, *nm;
	Tcl_Size len;

	if (objc != 3) {
	    Tcl_WrongNumArgs(interp, 2, objv, "type");
	    return TCL_ERROR;
	}
	w = Tcl_GetStringFromObj(objv[2], &len);
	tp = TclTypeParse(interp, w, len);
	if (tp == NULL) {
	    return TCL_ERROR;
	}
	nm = TclTypeOpsName(tp);
	Tcl_SetObjResult(interp, Tcl_NewStringObj(nm ? nm : "", -1));
	return TCL_OK;
    }
    if (strcmp(sub, "eq") == 0) {
	/* v17z : type eq A B : le même type résolu (variante comprise), ni
	 * la valeur ni les notes */
	Tcl_Obj *ga, *gb, *av[3];
	int same;

	if (objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "value value");
	    return TCL_ERROR;
	}
	{
	    /* v18f : deux valeurs typées ; une valeur nue n'a pas de type à
	     * comparer (type eq mm kg : deux chaînes, pas deux types) */
	    int k;

	    for (k = 2; k < 4; k++) {
		TclType *kt = NULL;

		if (TclAnnotInfo(objv[k], NULL, &kt, NULL, NULL) != 1
			|| kt == NULL) {
		    ERR(interp, "EQ", "type eq: the value \"%s\" has no type: "
			    "type eq compares the types of two values (for a "
			    "value and a type, write type is T $v; for two "
			    "types, type include)", Tcl_GetString(objv[k]));
		    return TCL_ERROR;
		}
	    }
	}
	av[0] = objv[0];
	av[1] = objv[1];
	av[2] = objv[2];
	if (TypeGetCmd(interp, 3, av) != TCL_OK) {
	    return TCL_ERROR;
	}
	ga = Tcl_GetObjResult(interp);
	Tcl_IncrRefCount(ga);
	av[2] = objv[3];
	if (TypeGetCmd(interp, 3, av) != TCL_OK) {
	    Tcl_DecrRefCount(ga);
	    return TCL_ERROR;
	}
	gb = Tcl_GetObjResult(interp);
	same = (strcmp(Tcl_GetString(ga), Tcl_GetString(gb)) == 0);
	Tcl_DecrRefCount(ga);
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(same));
	return TCL_OK;
    }
    if (strcmp(sub, "include") == 0) {
	/* v17z : type include U T : toute valeur de T entre dans U sans
	 * cast ni échec possible, égale à elle-même ; T peut être S.v */
	TclType *u, *t;
	Tcl_Size ul, tl;
	const char *ut, *tt;
	int tv = -1;

	if (objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "type type");
	    return TCL_ERROR;
	}
	ut = Tcl_GetStringFromObj(objv[2], &ul);
	tt = Tcl_GetStringFromObj(objv[3], &tl);
	u = TclTypeParseTypeOrVariant(interp, ut, ul);
	if (u == NULL) {
	    goto notAType;
	}
	if (!TclTypeParsesQuietly(interp, tt, tl)) {
	    t = TclTypeParseTypeOrVariant(interp, tt, tl);
	    if (t == NULL) {
		goto notAType;
	    }
	    if (t->kind == TCLT_SUM) {
		/* S/v : une valeur de la variante v de S */
		const char *dot = strrchr(tt, '/');
		Tcl_Obj *nm = Tcl_NewStringObj(dot + 1, -1);

		Tcl_IncrRefCount(nm);
		tv = (int) TclTypeFieldIndex(t, Tcl_GetString(nm));
		Tcl_DecrRefCount(nm);
	    }
	} else {
	    t = TclTypeParse(interp, tt, tl);
	}
	if (tv >= 0) {
	    /* S/v dans U : U inclut S, ou U inclut la charge de v (une somme
	     * se lit comme sa variante) quand U n'est pas une somme */
	    Tcl_SetObjResult(interp, Tcl_NewBooleanObj(TclTypesTypeIncludes(u, t, 0)
		    || (u->kind != TCLT_SUM && t->fields[tv].type != NULL
		    && TclTypesTypeIncludes(u, t->fields[tv].type, 0))));
	    return TCL_OK;
	}
	Tcl_SetObjResult(interp, Tcl_NewBooleanObj(TclTypesTypeIncludes(u, t, 0)));
	return TCL_OK;

      notAType:
	/* v18f : une valeur à la place d'un type : le dire */
	Tcl_AppendResult(interp, " (type include takes two types; for a "
		"value, write type is ", ut, " $value)", (char *) NULL);
	return TCL_ERROR;
    }
    if (strcmp(sub, "literal") == 0 || (strcmp(sub, "variant") == 0
	    && objc >= 4 && strcmp(Tcl_GetString(objv[2]), "-of") == 0)) {
	/*
	 * v17z : type variant -of T ?NAME? : les variantes nommées de T (ou
	 * le type de la charge de NAME) ; type literal -of T : ses littéraux.
	 */
	int lit = (sub[0] == 'l');
	TclType *tp;
	Tcl_Obj *res;
	Tcl_Size i, tl;
	const char *tt;

	if (lit ? (objc != 4 || strcmp(Tcl_GetString(objv[2]), "-of") != 0)
		: (objc != 4 && objc != 5)) {
	    Tcl_WrongNumArgs(interp, 2, objv, lit ? "-of type"
		    : "-of type ?variant?");
	    return TCL_ERROR;
	}
	tt = Tcl_GetStringFromObj(objv[3], &tl);
	tp = (tl > 0) ? TclTypeParseTypeOrVariant(interp, tt, tl) : NULL;
	if (tp == NULL) {
	    if (tl == 0) {
		ERR(interp, "VARIANT", "type %s -of: empty type name", sub);
	    }
	    return TCL_ERROR;
	}
	while (tp->kind != TCLT_SUM && tp->under != NULL) {
	    tp = tp->under;		/* un nominal sur une somme */
	}
	if (tp->kind != TCLT_SUM) {
	    ERR(interp, "VARIANT", "type %s -of: %s is not a sum", sub,
		    tp->name);
	    return TCL_ERROR;
	}
	if (objc == 5) {
	    Tcl_Size k = TclTypeFieldIndex(tp, Tcl_GetString(objv[4]));

	    if (k < 0 || tp->fields[k].type == NULL) {
		ERR(interp, "VARIANT", "type variant -of %s: no variant \"%s\""
			"%s", tp->name, Tcl_GetString(objv[4]),
			(k >= 0 || TclTypeSumLiteralIndex(tp, objv[4]) >= 0)
			? " (a literal of it: a literal has no payload)" : "");
		return TCL_ERROR;
	    }
	    Tcl_SetObjResult(interp, Tcl_NewStringObj(
		    tp->fields[k].type->name, TCL_AUTO_LENGTH));
	    return TCL_OK;
	}
	res = Tcl_NewListObj(0, NULL);
	for (i = 0; i < tp->nfields; i++) {
	    if (lit && tp->fields[i].type == NULL
		    && tp->fields[i].literal != NULL) {
		Tcl_ListObjAppendElement(NULL, res, tp->fields[i].literal);
	    } else if (!lit && tp->fields[i].type != NULL
		    && tp->fields[i].name != NULL) {
		Tcl_ListObjAppendElement(NULL, res, tp->fields[i].name);
	    }
	}
	Tcl_SetObjResult(interp, res);
	return TCL_OK;
    }
    if (strcmp(sub, "variant") == 0) {
	/* v16w : type variant VALEUR : le nom de la variante d'une valeur
	 * d'une somme ou d'une union ; v18e : un littéral, son nom ; avec
	 * NAME, la même charge sous la variante NAME (une nouvelle valeur) */
	TclType *tp = NULL;
	Tcl_Obj *content = NULL;
	int v = -1;

	if (objc != 3 && objc != 4) {
	    Tcl_WrongNumArgs(interp, 2, objv, "value ?variant?");
	    return TCL_ERROR;
	}
	if (TclAnnotInfo(objv[2], &content, &tp, &v, NULL) != 1
		|| tp == NULL) {
	    ERR(interp, "VARIANT", "type variant: the value \"%s\" has no "
		    "type", Tcl_GetString(objv[2]));
	    return TCL_ERROR;
	}
	if (tp->kind != TCLT_SUM) {
	    ERR(interp, "VARIANT", "type variant: the value is a %s, not a "
		    "sum", tp->name);
	    return TCL_ERROR;
	}
	if (TclSumTagged(tp)) {
	    v = TclSumDecode(tp, content, NULL);
	} else if (v < 0) {
	    TclTypeValidate(NULL, tp, content, -1, &v);
	}
	if (objc == 4) {
	    /* réétiqueter : la même charge, lue sous la variante NAME */
	    Tcl_Size k = TclTypeFieldIndex(tp, Tcl_GetString(objv[3]));
	    Tcl_Obj *copy, *nv;

	    if (k < 0 && (k = TclTypeSumLiteralIndex(tp, objv[3])) >= 0) {
		/* v18e : un littéral, variante à valeur unique : la valeur
		 * doit être ce littéral */
		if (strcmp(Tcl_GetString(content),
			Tcl_GetString(tp->fields[k].literal)) != 0) {
		    ERR(interp, "VARIANT", "type variant: the variant %s of %s "
			    "is the value \"%s\", not \"%s\"",
			    Tcl_GetString(objv[3]), tp->name,
			    Tcl_GetString(tp->fields[k].literal),
			    Tcl_GetString(content));
		    return TCL_ERROR;
		}
		nv = TclNewAnnotated(interp, TclTypeSumRoot(tp), (int) k,
			tp->fields[k].literal);
		Tcl_SetObjResult(interp, TclAnnotCarryNotes(objv[2], nv));
		return TCL_OK;
	    }
	    if (k < 0 || tp->fields[k].type == NULL) {
		ERR(interp, "VARIANT", "type variant: %s has no variant \"%s\""
			"%s", tp->name, Tcl_GetString(objv[3]),
			(k >= 0 || TclTypeSumLiteralIndex(tp, objv[3]) >= 0)
			? " (a literal of it is its own value: write it)" : "");
		return TCL_ERROR;
	    }
	    copy = Tcl_DuplicateObj(content);
	    Tcl_IncrRefCount(copy);
	    if (TclTypeComplete(interp, tp, copy, (int) k, NULL) != TCL_OK) {
		Tcl_DecrRefCount(copy);
		if (v >= 0 && v < tp->nfields && v != k
			&& TclTypeHasVariantRule(interp, tp, v, (int) k)) {
		    Tcl_AppendObjToObj(Tcl_GetObjResult(interp), Tcl_ObjPrintf(
			    " (to convert it, use type cast %s/%s)", tp->name,
			    Tcl_GetString(objv[3])));
		}
		return TCL_ERROR;
	    }
	    nv = TclNewAnnotated(interp, tp, (int) k, copy);
	    Tcl_DecrRefCount(copy);
	    if (nv == NULL) {
		return TCL_ERROR;
	    }
	    Tcl_SetObjResult(interp, TclAnnotCarryNotes(objv[2], nv));
	    return TCL_OK;
	}
	if (v < 0 || v >= tp->nfields) {
	    ERR(interp, "VARIANT", "type variant: no variant of %s",
		    tp->name);
	    return TCL_ERROR;
	}
	/* v18e : un littéral est une variante à valeur unique : son nom est
	 * sa valeur (M/auto) */
	Tcl_SetObjResult(interp, tp->fields[v].name != NULL
		? tp->fields[v].name : tp->fields[v].literal != NULL
		? tp->fields[v].literal : Tcl_NewWideIntObj(v));
	return TCL_OK;
    }
    ERR(interp, "SUBCMD", "bad subcommand \"%s\": must be def, alias, "
	    "call, canonic, cast, convert, debug, deref, eq, export, fold, forget, get, include, is, literal, map, match, meta, ops, parse, proc, repeat, sweep, unfold, var, variant "
	    "or binary", sub);
    return TCL_ERROR;
}

/* Exports pour tclTypeGeneric.c. */

TclType *
TclTypesNewType(TypeData *d, TclTypeKind kind, const char *name)
{
    return TclTypeNewType(d, kind, name);
}

int
TclTypesInhabited(const TclType *tp, const TclType **stack, int depth)
{
    return TclTypeInhabited(tp, stack, depth);
}

void
TclTypesCopyInto(TclType *into, const TclType *res)
{
    TclTypeCopyInto(into, res);
}

int
TclTypesCheckNewName(Tcl_Interp *interp, TypeData *d, const char *name)
{
    return CheckNewName(interp, d, name);
}
