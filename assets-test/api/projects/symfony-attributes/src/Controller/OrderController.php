<?php
namespace App\Controller;

use App\Dto\CreateOrder;
use Symfony\Bundle\FrameworkBundle\Controller\AbstractController;
use Symfony\Component\HttpFoundation\JsonResponse;
use Symfony\Component\HttpFoundation\Request;
use Symfony\Component\HttpKernel\Attribute\MapQueryParameter;
use Symfony\Component\HttpKernel\Attribute\MapRequestPayload;
use Symfony\Component\Routing\Attribute\Route;

#[Route('/api/orders', name: 'order_')]
class OrderController extends AbstractController
{
    #[Route('', name: 'list', methods: ['GET'])]
    public function list(#[MapQueryParameter] int $page = 1, #[MapQueryParameter] ?string $status = null): JsonResponse
    {
        return $this->json([]);
    }

    #[Route('/{id}', name: 'show', methods: ['GET'], requirements: ['id' => '\d+'])]
    public function show(int $id, Request $request): JsonResponse
    {
        $lang = $request->query->get('lang', 'de');
        $token = $request->headers->get('X-Api-Key');
        return $this->json(['id' => $id]);
    }

    #[Route('', name: 'create', methods: ['POST'])]
    public function create(#[MapRequestPayload] CreateOrder $order): JsonResponse
    {
        return $this->json($order, 201);
    }

    #[Route('/{id}/note', name: 'note', methods: ['PUT'])]
    public function note(int $id, Request $request): JsonResponse
    {
        $data = json_decode($request->getContent(), true);
        $text = $data['note']['text'];
        $author = $data['author'] ?? 'unknown';
        return $this->json(['saved' => true]);
    }

    #[Route('/{id}/attachment', name: 'attach', methods: ['POST'])]
    public function attach(int $id, Request $request): JsonResponse
    {
        $file = $request->files->get('document');
        $title = $request->request->get('title');
        return $this->json(['ok' => true]);
    }

    #[Route('/overview', name: 'overview')]
    public function overview(): \Symfony\Component\HttpFoundation\Response
    {
        return $this->render('order/overview.html.twig');
    }
}
