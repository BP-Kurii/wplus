<?php
namespace App\Dto;

final class Address
{
    public function __construct(
        public readonly string $street,
        public readonly int $zip,
        public readonly Country $country = Country::Germany,
    ) {
    }
}
