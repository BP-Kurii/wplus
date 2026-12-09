<?php
namespace App\Entity;

class User
{
    public string $name;
    public ?string $email = null;
    public int $age;
}
