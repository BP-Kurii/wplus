<?php
namespace App\Controller;

use App\Service\ImportService;
use OpenApi\Attributes as OA;
use Symfony\Component\HttpFoundation\JsonResponse;
use Symfony\Component\HttpFoundation\RequestStack;

class UserController
{
    public function __construct(private RequestStack $requestStack, private ImportService $importer)
    {
    }

    #[OA\Tag(name: 'Users')]
    #[OA\Get(summary: 'Search users')]
    #[OA\Parameter(name: 'q', in: 'query', required: true, description: 'Search text', schema: new OA\Schema(type: 'string'))]
    #[OA\Parameter(name: 'limit', in: 'query', schema: new OA\Schema(type: 'integer'))]
    public function search(): JsonResponse
    {
        return new JsonResponse([]);
    }

    #[OA\Tag(name: 'Users')]
    public function import(): JsonResponse
    {
        $request = $this->requestStack->getCurrentRequest();
        return $this->importer->run($request);
    }
}
