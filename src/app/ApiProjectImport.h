#pragma once

#include "ApiImport.h"

namespace wplus::Api {

// Requests from the source code of a web project: Symfony (route attributes and
// annotations, config/routes.yaml and .php, what the controllers read from the request, the
// classes a JSON body is turned into, Nelmio/OpenAPI attributes; an OpenAPI file in the
// project is used as it is), Flask and FastAPI (decorators, blueprints/routers, request
// reads, Pydantic models). The code is only read, never run.
ApiImportResult importProject(const QString &folder);

// "Symfony", "Flask", "FastAPI" or empty when the folder is none of them.
QString projectFramework(const QString &folder);

} // namespace wplus::Api
