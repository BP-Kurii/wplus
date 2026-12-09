<?php
namespace App\Controller;

use Symfony\Component\HttpFoundation\JsonResponse;

class HealthController
{
    public function check(): JsonResponse
    {
        return new JsonResponse(['ok' => true]);
    }
}
