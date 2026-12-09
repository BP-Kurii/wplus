<?php
namespace App\Service;

use App\Entity\UserList;
use Symfony\Component\HttpFoundation\JsonResponse;
use Symfony\Component\HttpFoundation\Request;
use Symfony\Component\Serializer\SerializerInterface;

class ImportService
{
    public function __construct(private SerializerInterface $serializer)
    {
    }

    public function run(Request $request): JsonResponse
    {
        $content = $request->getContent();
        $list = $this->serializer->deserialize($content, UserList::class, 'json');
        return new JsonResponse(['count' => 0]);
    }
}
