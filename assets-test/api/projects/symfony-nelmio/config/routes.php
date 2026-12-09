<?php
use Symfony\Component\Routing\Loader\Configurator\RoutingConfigurator;

return function (RoutingConfigurator $routes) {
    $routes->add('user_search', '/api/users/search')
        ->controller('App\Controller\UserController::search')
        ->methods(['GET']);
    $routes->add('user_import', '/api/users/import')
        ->controller([App\Controller\UserController::class, 'import']);
};
