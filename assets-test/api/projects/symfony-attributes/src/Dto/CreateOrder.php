<?php
namespace App\Dto;

use Symfony\Component\Serializer\Attribute\SerializedName;

class CreateOrder
{
    public string $customer;
    #[SerializedName('delivery_date')]
    public ?\DateTimeImmutable $deliveryDate = null;
    public bool $express = false;
    public Address $address;
    /** @var Item[] */
    public array $items = [];
    public $tags;

    public function addTag(string $tag): void
    {
        $this->tags[] = $tag;
    }
}
