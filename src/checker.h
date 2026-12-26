#ifndef CY_CHECKER_H
#define CY_CHECKER_H

#include "cyclescript.h"
#include "parser.h"

enum CyStatus cy_check_ast(const CyAstNode* program, FILE* out, size_t* out_warning_count);

#endif /* CY_CHECKER_H */
