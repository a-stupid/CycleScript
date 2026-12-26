#ifndef CY_COMPILER_H
#define CY_COMPILER_H

#include "ast.h"
#include "object.h"

CyProto* cy_compile(CyVM* vm, const CyAstNode* program, const char* chunk_name,
                    char* err_buf, size_t err_buf_size);

#endif /* CY_COMPILER_H */
